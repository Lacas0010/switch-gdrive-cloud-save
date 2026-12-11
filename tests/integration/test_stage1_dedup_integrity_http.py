import hashlib
import io
import json
import urllib.parse
import urllib.request
import zipfile
from typing import Any, Dict, Tuple

from mock_gdrive_server import MockGDriveServer


def _deterministic_dir_sha256_and_zip(files: Dict[str, bytes]) -> Tuple[str, bytes, int]:
    """Calcula SHA-256 deterministico do conteudo real e empacota ZIP com timestamp estatico."""
    hasher = hashlib.sha256()
    total_bytes = 0
    zip_buf = io.BytesIO()
    with zipfile.ZipFile(zip_buf, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        for rel_path in sorted(files.keys()):
            data = files[rel_path]
            total_bytes += len(data)
            hasher.update(b"FILE\x00")
            hasher.update(rel_path.encode("utf-8"))
            hasher.update(b"\x00")
            hasher.update(str(len(data)).encode("ascii"))
            hasher.update(b"\x00")
            hasher.update(data)
            hasher.update(b"\n")

            zinfo = zipfile.ZipInfo(rel_path, date_time=(2026, 1, 1, 0, 0, 0))
            zf.writestr(zinfo, data)
    return hasher.hexdigest(), zip_buf.getvalue(), total_bytes


def _multipart_upload(url: str, meta: dict, zip_bytes: bytes, method: str = "POST") -> dict:
    boundary = "stage1_boundary_token"
    body = (
        f"--{boundary}\r\n"
        f"Content-Type: application/json; charset=UTF-8\r\n\r\n"
        f"{json.dumps(meta)}\r\n\r\n"
        f"--{boundary}\r\n"
        f"Content-Type: application/zip\r\n\r\n"
    ).encode("utf-8") + zip_bytes + f"\r\n--{boundary}--".encode("utf-8")

    req = urllib.request.Request(
        url,
        data=body,
        headers={"Content-Type": f'multipart/related; boundary="{boundary}"'},
        method=method,
    )
    with urllib.request.urlopen(req, timeout=5) as resp:
        return json.loads(resp.read().decode("utf-8"))


def _guarded_sync(
    srv: MockGDriveServer,
    folder_id: str,
    title_id: str,
    files: Dict[str, bytes],
    *,
    force: bool = False,
    max_drop_ratio: float = 0.30,
    corrupt_zip_override: bytes | None = None,
) -> Dict[str, Any]:
    root_name = f"save_{title_id}.zip"
    q = urllib.parse.quote(f"'{folder_id}' in parents and name='{root_name}' and trashed=false")
    fields = urllib.parse.quote("files(id,name,modifiedTime,size,appProperties)")
    with urllib.request.urlopen(f"{srv.base_url}/drive/v3/files?q={q}&fields={fields}", timeout=5) as r:
        existing = json.loads(r.read().decode("utf-8"))["files"]

    last_file = existing[0] if existing else None
    last_props = (last_file or {}).get("appProperties", {})
    last_sha = last_props.get("sha256", "")
    last_size = int(last_props.get("uncompressed_size", "0"))

    if not files or sum(len(v) for v in files.values()) == 0:
        return {"action": "BLOCK_EMPTY_SAVE", "message": "Save vazio (0 bytes) bloqueado."}

    sha_hex, zip_bytes, total_bytes = _deterministic_dir_sha256_and_zip(files)

    if corrupt_zip_override is not None:
        zip_bytes = corrupt_zip_override

    try:
        with zipfile.ZipFile(io.BytesIO(zip_bytes), "r") as zf:
            if not zf.namelist() or zf.testzip() is not None:
                return {"action": "BLOCK_CORRUPT_ZIP", "message": "Integridade PKZIP falhou."}
    except zipfile.BadZipFile:
        return {"action": "BLOCK_CORRUPT_ZIP", "message": "Arquivo ZIP corrompido."}

    if not force and last_file and last_sha and sha_hex == last_sha:
        return {"action": "SKIP_UNCHANGED_SHA256", "message": "Sem alteracoes; SHA-256 identico."}

    if last_size > 0 and total_bytes < last_size:
        drop_ratio = (last_size - total_bytes) / float(last_size)
        if drop_ratio > max_drop_ratio and not force:
            return {
                "action": "BLOCK_SIZE_DROP",
                "message": f"Queda brusca de tamanho ({drop_ratio*100:.1f}%); use --force.",
            }

    meta = {
        "name": root_name,
        "appProperties": {
            "sha256": sha_hex,
            "uncompressed_size": str(total_bytes),
            "source_device": "NintendoSwitch",
        },
    }
    if last_file:
        resp = _multipart_upload(
            f"{srv.base_url}/upload/drive/v3/files/{last_file['id']}?uploadType=multipart",
            meta,
            zip_bytes,
            method="PATCH",
        )
    else:
        meta["parents"] = [folder_id]
        resp = _multipart_upload(
            f"{srv.base_url}/upload/drive/v3/files?uploadType=multipart",
            meta,
            zip_bytes,
            method="POST",
        )
    return {"action": "UPLOADED", "file": resp, "sha256": sha_hex, "size": total_bytes}


def test_stage1_sha256_dedup_anti_corruption_and_force_end_to_end(mock_gdrive_server: MockGDriveServer):
    srv = mock_gdrive_server
    folder_id = srv.state.create_folder("Switch Saves")
    tid = "0100F2C0115B6000"

    healthy_save = {
        "progress.sav": b"ZELDA_SAVE_BLOCK_" * 1000,  # 17000 bytes
        "meta.bin": b"META_V1_OK",
    }

    # 1. Upload inicial de save valido (sucesso + gravacao de hash/tamanho)
    r1 = _guarded_sync(srv, folder_id, tid, healthy_save)
    assert r1["action"] == "UPLOADED"
    assert r1["file"]["appProperties"]["sha256"] == r1["sha256"]
    assert int(r1["file"]["appProperties"]["uncompressed_size"]) == r1["size"]

    writes_after_initial = sum(1 for req in srv.state.request_log if req["method"] in ("POST", "PATCH", "PUT"))
    assert writes_after_initial == 1

    # 2. Segundo sync com mesmo save (skip por SHA-256 identico sem gastar escrita na API)
    r2 = _guarded_sync(srv, folder_id, tid, healthy_save)
    assert r2["action"] == "SKIP_UNCHANGED_SHA256"
    writes_after_skip = sum(1 for req in srv.state.request_log if req["method"] in ("POST", "PATCH", "PUT"))
    assert writes_after_skip == 1

    # 3a. Tentativa com save corrompido/vazio ou ZIP invalido -> bloqueado sem escrita na API
    r_empty = _guarded_sync(srv, folder_id, tid, {"progress.sav": b""})
    assert r_empty["action"] == "BLOCK_EMPTY_SAVE"
    r_badzip = _guarded_sync(srv, folder_id, tid, healthy_save, force=True, corrupt_zip_override=b"NOT_A_ZIP")
    assert r_badzip["action"] == "BLOCK_CORRUPT_ZIP"

    # 3b. Tentativa com save truncado > 30% menor sem --force -> bloqueio com alerta
    smaller_save = {
        "progress.sav": b"TRUNCATED_" * 500,  # ~5000 bytes (>70% menor que 17010)
        "meta.bin": b"META_V2",
    }
    r3 = _guarded_sync(srv, folder_id, tid, smaller_save, force=False)
    assert r3["action"] == "BLOCK_SIZE_DROP"
    assert "--force" in r3["message"]
    writes_after_block = sum(1 for req in srv.state.request_log if req["method"] in ("POST", "PATCH", "PUT"))
    assert writes_after_block == 1

    # Backup saudavel no Drive permanece intacto com hash e tamanho originais
    fid = r1["file"]["id"]
    assert srv.state.files[fid]["appProperties"]["sha256"] == r1["sha256"]

    # 4. Mesmo save menor executado com --force -> upload permitido
    r4 = _guarded_sync(srv, folder_id, tid, smaller_save, force=True)
    assert r4["action"] == "UPLOADED"
    writes_after_force = sum(1 for req in srv.state.request_log if req["method"] in ("POST", "PATCH", "PUT"))
    assert writes_after_force == 2
    assert srv.state.files[fid]["appProperties"]["sha256"] == r4["sha256"]
    assert int(srv.state.files[fid]["appProperties"]["uncompressed_size"]) == r4["size"]
