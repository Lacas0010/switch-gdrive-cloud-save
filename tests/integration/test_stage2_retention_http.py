import datetime
import json
import urllib.parse
import urllib.request
from typing import Any, Dict, List, Set, Tuple

from mock_gdrive_server import MockGDriveServer


def _iso_utc(dt: datetime.datetime) -> str:
    return dt.astimezone(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def _iso_week_key(iso_str: str) -> str:
    dt = datetime.datetime.strptime(iso_str, "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=datetime.timezone.utc)
    iso_year, iso_week, _ = dt.isocalendar()
    return f"{iso_year:04d}-W{iso_week:02d}"


def _list_all_paginated(srv: MockGDriveServer, folder_id: str, page_size: int = 25) -> Tuple[List[Dict[str, Any]], int]:
    q = urllib.parse.quote(f"'{folder_id}' in parents and trashed=false")
    fields = urllib.parse.quote("nextPageToken,files(id,name,modifiedTime,size,appProperties)")
    order = urllib.parse.quote("modifiedTime desc")

    all_files: List[Dict[str, Any]] = []
    page_token = ""
    pages_fetched = 0
    for _ in range(100):
        url = f"{srv.base_url}/drive/v3/files?q={q}&fields={fields}&pageSize={page_size}&orderBy={order}"
        if page_token:
            url += "&pageToken=" + urllib.parse.quote(page_token)
        with urllib.request.urlopen(url, timeout=5) as resp:
            data = json.loads(resp.read().decode("utf-8"))
        pages_fetched += 1
        all_files.extend(data.get("files", []))
        next_tok = data.get("nextPageToken", "")
        if not next_tok or next_tok == page_token:
            break
        page_token = next_tok
    return all_files, pages_fetched


def _run_retention_for_folder(
    srv: MockGDriveServer,
    account_folder_id: str,
    *,
    keep_recent: int = 5,
    keep_weekly: int = 8,
    dry_run: bool = False,
    upload_succeeded: bool = True,
    page_size: int = 25,
) -> Dict[str, Any]:
    files, pages_fetched = _list_all_paginated(srv, account_folder_id, page_size=page_size)
    logs: List[str] = []

    if not upload_succeeded:
        logs.append("GUARD upload_failed_guard: mantendo todos os backups existentes.")
        return {"kept": files, "removed": [], "pages_fetched": pages_fetched, "logs": logs}

    ordered = sorted(
        [f for f in files if not f["name"].startswith("save_")],
        key=lambda f: (f["modifiedTime"], f["id"]),
        reverse=True,
    )

    effective_recent = max(1, keep_recent)
    covered_weeks: Set[str] = set()
    kept: List[Dict[str, Any]] = []
    removed: List[Dict[str, Any]] = []
    recent_cnt = 0
    weekly_cnt = 0

    for item in ordered:
        wk = _iso_week_key(item["modifiedTime"])
        if recent_cnt < effective_recent:
            recent_cnt += 1
            covered_weeks.add(wk)
            kept.append(item)
            logs.append(f"{'[DRY-RUN] ' if dry_run else ''}KEEP {item['name']} [regra=recent_top{keep_recent}, semana={wk}]")
        elif keep_weekly > 0 and weekly_cnt < keep_weekly and wk not in covered_weeks:
            weekly_cnt += 1
            covered_weeks.add(wk)
            kept.append(item)
            logs.append(f"{'[DRY-RUN] ' if dry_run else ''}KEEP {item['name']} [regra=weekly_snapshot, semana={wk}]")
        else:
            removed.append(item)
            logs.append(f"{'[DRY-RUN] ' if dry_run else ''}REMOVE {item['name']} [regra=expired_excess, semana={wk}]")
            if not dry_run:
                req = urllib.request.Request(
                    f"{srv.base_url}/drive/v3/files/{item['id']}",
                    data=json.dumps({"trashed": True}).encode("utf-8"),
                    headers={"Content-Type": "application/json"},
                    method="PATCH",
                )
                with urllib.request.urlopen(req, timeout=5) as resp:
                    assert resp.status == 200

    return {"kept": kept, "removed": removed, "pages_fetched": pages_fetched, "logs": logs}


def test_stage2_retention_dry_run_active_and_pagination(mock_gdrive_server: MockGDriveServer):
    srv = mock_gdrive_server
    root_folder = srv.state.create_folder("Switch Saves")

    # Title A: 26 snapshots espalhados por 12 semanas ISO (multiplos backups na mesma semana)
    tid_a = "0100F2C0115B6000"
    fld_a_tid = srv.state.create_folder(tid_a, parent_id=root_folder)
    fld_a_acc = srv.state.create_folder("UID_A", parent_id=fld_a_tid)
    root_a_id = srv.state.seed_file(f"save_{tid_a}.zip", parent_id=root_folder, content=b"ROOT_A")

    base_monday = datetime.datetime(2026, 9, 14, 12, 0, tzinfo=datetime.timezone.utc)
    # Semanas 0..11; dentro de cada semana criamos 2 snapshots (10h e 18h) -> 24, mais +2 na semana 11
    a_snaps: List[Tuple[str, str]] = []
    for w in range(12):
        day = base_monday + datetime.timedelta(weeks=w)
        ts1 = _iso_utc(day)
        ts2 = _iso_utc(day + datetime.timedelta(hours=8))
        id1 = srv.state.seed_file(f"{tid_a}_UID_A_{int(day.timestamp())}_AA.zip", parent_id=fld_a_acc, modified_time=ts1)
        id2 = srv.state.seed_file(f"{tid_a}_UID_A_{int(day.timestamp())+28800}_BB.zip", parent_id=fld_a_acc, modified_time=ts2)
        a_snaps.append((id1, ts1))
        a_snaps.append((id2, ts2))
    # Mais 2 snapshots extras na semana 11
    ts_extra1 = _iso_utc(base_monday + datetime.timedelta(weeks=11, days=1))
    ts_extra2 = _iso_utc(base_monday + datetime.timedelta(weeks=11, days=2))
    id_e1 = srv.state.seed_file(f"{tid_a}_UID_A_E1_CC.zip", parent_id=fld_a_acc, modified_time=ts_extra1)
    id_e2 = srv.state.seed_file(f"{tid_a}_UID_A_E2_DD.zip", parent_id=fld_a_acc, modified_time=ts_extra2)
    a_snaps.extend([(id_e1, ts_extra1), (id_e2, ts_extra2)])

    # Title B: apenas 3 backups (< 5) -> todos sobrevivem
    tid_b = "0100000000010000"
    fld_b_acc = srv.state.create_folder("UID_B", parent_id=srv.state.create_folder(tid_b, parent_id=root_folder))
    for i in range(3):
        ts = _iso_utc(base_monday + datetime.timedelta(days=i))
        srv.state.seed_file(f"{tid_b}_UID_B_{i}_EE.zip", parent_id=fld_b_acc, modified_time=ts)

    # Title C: 10 backups + falha simulada de upload -> todos 10 sobrevivem
    tid_c = "01006A800016E000"
    fld_c_acc = srv.state.create_folder("UID_C", parent_id=srv.state.create_folder(tid_c, parent_id=root_folder))
    for i in range(10):
        ts = _iso_utc(base_monday + datetime.timedelta(weeks=i))
        srv.state.seed_file(f"{tid_c}_UID_C_{i}_FF.zip", parent_id=fld_c_acc, modified_time=ts)

    # Title D: 130 snapshots paginados em lotes de 25 -> testa nextPageToken de ponta a ponta
    tid_d = "01007EF00011E000"
    fld_d_acc = srv.state.create_folder("UID_D", parent_id=srv.state.create_folder(tid_d, parent_id=root_folder))
    for i in range(130):
        # Espalhados 1 por semana por 20 semanas + extras na mesma semana (i // 6 = semana)
        wk_off = i // 6
        sec_off = (i % 6) * 3600
        ts = _iso_utc(base_monday + datetime.timedelta(weeks=wk_off, seconds=sec_off))
        srv.state.seed_file(f"{tid_d}_UID_D_{i:03d}_77.zip", parent_id=fld_d_acc, modified_time=ts)

    # 1. Dry-Run em Title A: zero PATCH/DELETE e log claro com recent_top5 + weekly_snapshot
    writes_before = sum(1 for req in srv.state.request_log if req["method"] in ("PATCH", "DELETE"))
    dry_res_a = _run_retention_for_folder(srv, fld_a_acc, keep_recent=5, keep_weekly=8, dry_run=True, page_size=10)
    writes_after_dry = sum(1 for req in srv.state.request_log if req["method"] in ("PATCH", "DELETE"))
    assert writes_before == writes_after_dry
    assert dry_res_a["pages_fetched"] == 3  # 26 itens / 10 por pagina = 3 paginas
    # Semana 11 tem 4 snapshots -> todos os 4 cabem no top 5, junto com a versao mais nova da semana 10 (5o do top 5).
    # Restam semanas 9..2 (8 semanas) -> total mantido = 5 + 8 = 13, removidos = 13.
    assert len(dry_res_a["kept"]) == 13
    assert len(dry_res_a["removed"]) == 13
    assert any("recent_top5" in line and "[DRY-RUN]" in line for line in dry_res_a["logs"])
    assert any("weekly_snapshot" in line and "[DRY-RUN]" in line for line in dry_res_a["logs"])
    assert any("REMOVE " in line and "[DRY-RUN]" in line for line in dry_res_a["logs"])

    # 2. Modo ativo em todos os Title IDs:
    act_a = _run_retention_for_folder(srv, fld_a_acc, keep_recent=5, keep_weekly=8, dry_run=False, page_size=10)
    act_b = _run_retention_for_folder(srv, fld_b_acc, keep_recent=5, keep_weekly=8, dry_run=False, page_size=10)
    act_c = _run_retention_for_folder(
        srv, fld_c_acc, keep_recent=5, keep_weekly=8, dry_run=False, upload_succeeded=False, page_size=10
    )
    act_d = _run_retention_for_folder(srv, fld_d_acc, keep_recent=5, keep_weekly=8, dry_run=False, page_size=25)

    assert len(act_a["kept"]) == 13
    assert len(act_b["kept"]) == 3 and len(act_b["removed"]) == 0
    assert len(act_c["kept"]) == 10 and len(act_c["removed"]) == 0
    assert act_d["pages_fetched"] == 6  # ceil(130 / 25) = 6 paginas navegadas via nextPageToken
    assert len(act_d["kept"]) == 13  # 5 recentes + 8 semanais
    assert len(act_d["removed"]) == 117

    # Verifica estado real persistido no Drive (ativos restantes sem lixeira e raiz intacta)
    rem_a, _ = _list_all_paginated(srv, fld_a_acc, page_size=100)
    rem_b, _ = _list_all_paginated(srv, fld_b_acc, page_size=100)
    rem_c, _ = _list_all_paginated(srv, fld_c_acc, page_size=100)
    rem_d, _ = _list_all_paginated(srv, fld_d_acc, page_size=100)

    assert len(rem_a) == 13
    assert len(rem_b) == 3
    assert len(rem_c) == 10
    assert len(rem_d) == 13
    assert srv.state.files[root_a_id]["trashed"] is False
    assert root_a_id not in srv.state.trashed_ids
