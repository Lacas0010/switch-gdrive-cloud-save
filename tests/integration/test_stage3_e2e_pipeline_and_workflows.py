import datetime
import http.server
import importlib.util
import json
import os
import re
import socketserver
import threading
import urllib.request
from pathlib import Path
from typing import Any, Dict, List

from mock_gdrive_server import MockGDriveServer
from test_stage1_dedup_integrity_http import _guarded_sync
from test_stage2_retention_http import _list_all_paginated, _run_retention_for_folder

REPO_ROOT = Path(__file__).resolve().parents[2]


class _MockTitleDbServer:
    """Servidor HTTP local simulando blawar/titledb e modo offline/erro."""

    def __init__(self, payload: Dict[str, Any], fail_mode: bool = False) -> None:
        self.payload = payload
        self.fail_mode = fail_mode
        self._httpd = None
        self._thread = None

    def __enter__(self) -> "_MockTitleDbServer":
        parent = self

        class _Handler(http.server.BaseHTTPRequestHandler):
            def log_message(self, format: str, *args: Any) -> None:
                return

            def do_GET(self) -> None:
                if parent.fail_mode:
                    body = b"Service Unavailable"
                    self.send_response(503)
                    self.send_header("Content-Length", str(len(body)))
                    self.end_headers()
                    self.wfile.write(body)
                    return
                body = json.dumps(parent.payload).encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "application/json; charset=UTF-8")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

        self._httpd = socketserver.TCPServer(("127.0.0.1", 0), _Handler)
        self._thread = threading.Thread(target=self._httpd.serve_forever, daemon=True)
        self._thread.start()
        return self

    def __exit__(self, exc_type: Any, exc: Any, tb: Any) -> None:
        if self._httpd:
            self._httpd.shutdown()
            self._httpd.server_close()

    @property
    def url(self) -> str:
        assert self._httpd is not None
        host, port = self._httpd.server_address[:2]
        return f"http://{host}:{port}/US.en.json"


class PyTitleResolver:
    """Espelho do algoritmo Utils::TitleResolver para verificacao E2E em Python."""

    def __init__(self, custom_path: Path, cache_path: Path, remote_url: str = "") -> None:
        self.custom: Dict[str, str] = {}
        self.db: Dict[str, str] = {}
        self.cache_path = cache_path
        self.remote_url = remote_url
        self._load_map(custom_path, self.custom)
        self._load_map(cache_path, self.db)

    @staticmethod
    def _load_map(path: Path, target: Dict[str, str]) -> None:
        if not path.is_file():
            return
        data = json.loads(path.read_text(encoding="utf-8"))
        for k, v in data.items():
            if isinstance(k, str) and k.startswith("_"):
                continue
            if isinstance(v, str):
                target[k.upper()] = v
            elif isinstance(v, dict) and "name" in v:
                tid = str(v.get("id") or k).upper()
                if v["name"]:
                    target[tid] = str(v["name"])

    def refresh_silently(self) -> bool:
        if not self.remote_url:
            return bool(self.db)
        try:
            with urllib.request.urlopen(self.remote_url, timeout=2) as resp:
                if resp.status != 200:
                    return bool(self.db)
                raw = json.loads(resp.read().decode("utf-8"))
            for k, v in raw.items():
                if isinstance(k, str) and k.startswith("_"):
                    continue
                if isinstance(v, dict) and v.get("id") and v.get("name"):
                    self.db[str(v["id"]).upper()] = str(v["name"])
                elif isinstance(v, str):
                    self.db[k.upper()] = v
            self.cache_path.parent.mkdir(parents=True, exist_ok=True)
            self.cache_path.write_text(json.dumps(self.db, ensure_ascii=False, indent=2), encoding="utf-8")
            return True
        except Exception:
            return bool(self.db)

    def format_for_log(self, title_id: str) -> str:
        tid = title_id.upper()
        name = self.custom.get(tid) or self.db.get(tid) or "Título Desconhecido"
        return f"{name} [{tid}]"


def test_stage3_title_resolution_offline_fallback_and_full_pipeline(tmp_path: Path, mock_gdrive_server: MockGDriveServer):
    repo_custom = REPO_ROOT / "custom_titles.json"
    repo_cache = REPO_ROOT / "data" / "titledb_cache.json"
    assert repo_custom.is_file()
    assert repo_cache.is_file()

    temp_cache = tmp_path / "titledb_cache.json"
    temp_cache.write_text(repo_cache.read_text(encoding="utf-8"), encoding="utf-8")

    external_titledb = {
        "0": {"id": "01007EF00011E000", "name": "The Legend of Zelda: Breath of the Wild"},
        "1": {"id": "010055D009F78000", "name": "Fire Emblem Engage"},
        # Sobrescrito pelo custom_titles.json abaixo
        "2": {"id": "0100F2C0115B6000", "name": "External Placeholder TOTK"},
    }

    # 1 + 2 + 3. Base externa + overrides customizados + ID desconhecido
    with _MockTitleDbServer(external_titledb, fail_mode=False) as srv_db:
        resolver = PyTitleResolver(repo_custom, temp_cache, srv_db.url)
        assert resolver.refresh_silently() is True
        assert resolver.format_for_log("01007EF00011E000") == "The Legend of Zelda: Breath of the Wild [01007EF00011E000]"
        assert resolver.format_for_log("010055D009F78000") == "Fire Emblem Engage [010055D009F78000]"
        assert resolver.format_for_log("0100000000000001") == "Pokémon Pokopia [0100000000000001]"
        assert resolver.format_for_log("0100F43008C44000") == "Pokémon Legends: Z-A [0100F43008C44000]"
        assert resolver.format_for_log("0100F2C0115B6000") == "The Legend of Zelda: Tears of the Kingdom [0100F2C0115B6000]"
        assert resolver.format_for_log("0100DEADBEEF0000") == "Título Desconhecido [0100DEADBEEF0000]"

    # 4. Falha de rede usando apenas o cache local silenciosamente
    with _MockTitleDbServer({}, fail_mode=True) as failing_db:
        offline_resolver = PyTitleResolver(repo_custom, temp_cache, failing_db.url)
        assert offline_resolver.refresh_silently() is True
        assert offline_resolver.format_for_log("010055D009F78000") == "Fire Emblem Engage [010055D009F78000]"
        assert offline_resolver.format_for_log("0100000000000001") == "Pokémon Pokopia [0100000000000001]"

    # 5. Simulacao ponta a ponta do pipeline completo (Etapas 1 + 2 + 3 juntas)
    srv = mock_gdrive_server
    root_folder = srv.state.create_folder("Switch Saves")
    pipeline_logs: List[str] = []

    titles = [
        ("0100000000000001", {"poke.sav": b"POKOPIA_SAVE_" * 800}),
        ("0100F43008C44000", {"za.bin": b"LEGENDS_ZA_DATA_" * 800}),
        ("01007EF00011E000", {"botw.sav": b"BOTW_DATA_" * 800}),
        ("0100DEADBEEF0000", {"unk.dat": b"UNKNOWN_SAVE_" * 800}),
    ]

    for tid, payload in titles:
        label = offline_resolver.format_for_log(tid)
        # Etapa 1a: upload inicial valido
        r_init = _guarded_sync(srv, root_folder, tid, payload)
        assert r_init["action"] == "UPLOADED"
        pipeline_logs.append(f"[SYNC] {label} - Backup concluído (SHA-256={r_init['sha256'][:12]})")

        # Etapa 1b: skip por SHA-256
        r_skip = _guarded_sync(srv, root_folder, tid, payload)
        assert r_skip["action"] == "SKIP_UNCHANGED_SHA256"
        pipeline_logs.append(f"[SYNC] {label} - {r_skip['message']}")

        # Etapa 1c: bloqueio por queda >30% + liberacao com --force
        small_payload = {k: b"TINY" * 10 for k in payload.keys()}
        r_block = _guarded_sync(srv, root_folder, tid, small_payload, force=False)
        assert r_block["action"] == "BLOCK_SIZE_DROP"
        pipeline_logs.append(f"[SYNC] {label} - {r_block['message']}")

        r_force = _guarded_sync(srv, root_folder, tid, small_payload, force=True)
        assert r_force["action"] == "UPLOADED"
        pipeline_logs.append(f"[SYNC] {label} - Upload forcado concluido (--force)")

        # Etapa 2: rotacao em 16 snapshots semanais (dry-run + ativo) com nomes nos logs
        tid_fld = srv.state.create_folder(tid, parent_id=root_folder)
        acc_fld = srv.state.create_folder("ACC1", parent_id=tid_fld)
        base_dt = datetime.datetime(2026, 8, 10, 12, 0, tzinfo=datetime.timezone.utc)
        for w in range(16):
            ts = (base_dt + datetime.timedelta(weeks=w)).strftime("%Y-%m-%dT%H:%M:%SZ")
            srv.state.seed_file(f"{tid}_ACC1_{w}_AB.zip", parent_id=acc_fld, modified_time=ts)

        dry = _run_retention_for_folder(srv, acc_fld, keep_recent=5, keep_weekly=8, dry_run=True, page_size=4)
        for entry in dry["logs"]:
            pipeline_logs.append(f"[SYNC] {label} - {entry}")
        act = _run_retention_for_folder(srv, acc_fld, keep_recent=5, keep_weekly=8, dry_run=False, page_size=4)
        rem, _ = _list_all_paginated(srv, acc_fld)
        assert len(rem) == 13  # 5 recent + 8 weekly snapshots preserved
        assert len(act["removed"]) == 3

    joined = "\n".join(pipeline_logs)
    assert "Pokémon Pokopia [0100000000000001]" in joined
    assert "Pokémon Legends: Z-A [0100F43008C44000]" in joined
    assert "The Legend of Zelda: Breath of the Wild [01007EF00011E000]" in joined
    assert "Título Desconhecido [0100DEADBEEF0000]" in joined


def test_github_actions_workflows_valid_syntax():
    wf_dir = REPO_ROOT / ".github" / "workflows"
    yml_files = sorted(wf_dir.glob("*.yml"))
    assert len(yml_files) >= 3

    has_pyyaml = importlib.util.find_spec("yaml") is not None
    yaml_mod = __import__("yaml") if has_pyyaml else None

    for yml in yml_files:
        text = yml.read_text(encoding="utf-8")
        # Regras estruturais YAML (sem tabs, blocos basicos do GitHub Actions)
        for idx, line in enumerate(text.splitlines(), start=1):
            assert "\t" not in line, f"Tab encontrada em {yml.name}:{idx}"
        if yaml_mod is not None:
            parsed = yaml_mod.safe_load(text)
            assert isinstance(parsed, dict)
            # Nota: PyYAML interpreta chave 'on:' como True (YAML 1.1) ou 'on' (YAML 1.2)
            assert "name" in parsed
            assert ("on" in parsed) or (True in parsed)
            assert "jobs" in parsed and isinstance(parsed["jobs"], dict) and len(parsed["jobs"]) > 0
        else:
            assert re.search(r"^name:\s+\S+", text, re.MULTILINE)
            assert re.search(r"^on:\s*$", text, re.MULTILINE)
            assert re.search(r"^jobs:\s*$", text, re.MULTILINE)
