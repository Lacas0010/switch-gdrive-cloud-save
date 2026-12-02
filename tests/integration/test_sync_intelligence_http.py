import json
import urllib.parse
import urllib.request
import zlib

from mock_gdrive_server import MockGDriveServer


def _multipart_upload(url: str, meta: dict, zip_bytes: bytes, method: str = "POST") -> dict:
    boundary = "test_sync_intel_boundary"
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


def test_app_properties_skip_and_snapshot_gc_against_mock_server(mock_gdrive_server: MockGDriveServer):
    srv = mock_gdrive_server
    root_folder = srv.state.create_folder("Switch Saves")
    acc_folder = srv.state.create_folder("A4F1092B", parent_id=root_folder)

    save_payload = b"PK\x03\x04SAVE_PAYLOAD_V1"
    crc_hex = f"{zlib.crc32(save_payload) & 0xFFFFFFFF:08X}"

    # 1. Upload raiz com appProperties
    root_file = _multipart_upload(
        f"{srv.base_url}/upload/drive/v3/files?uploadType=multipart",
        {
            "name": "save_0100F2C0115B6000.zip",
            "parents": [root_folder],
            "appProperties": {
                "crc32": crc_hex,
                "uncompressed_size": "8192",
                "source_device": "NintendoSwitch",
            },
        },
        save_payload,
    )

    # 2. Lista com fields incluindo appProperties
    q = urllib.parse.quote(f"'{root_folder}' in parents and trashed=false")
    fields = urllib.parse.quote("files(id,name,modifiedTime,size,appProperties)")
    with urllib.request.urlopen(f"{srv.base_url}/drive/v3/files?q={q}&fields={fields}", timeout=5) as r:
        listed = json.loads(r.read().decode("utf-8"))["files"]

    root_entries = [f for f in listed if f["name"] == "save_0100F2C0115B6000.zip"]
    assert len(root_entries) == 1
    assert root_entries[0]["appProperties"]["crc32"] == crc_hex
    assert root_entries[0]["appProperties"]["uncompressed_size"] == "8192"

    # Skip decision simulation: mesmo CRC local no manifest + root presente -> skip
    manifest = {"0100F2C0115B6000": crc_hex}
    should_skip = (manifest.get("0100F2C0115B6000") == crc_hex and len(root_entries) == 1)
    assert should_skip is True

    # 3. Garbage Collection de snapshots (max_snapshots = 3 em 5 snapshots)
    snap_ids = []
    for idx in range(5):
        s = _multipart_upload(
            f"{srv.base_url}/upload/drive/v3/files?uploadType=multipart",
            {
                "name": f"0100F2C0115B6000_A4F1092B_{1796000000 + idx * 100}_{crc_hex}.zip",
                "parents": [acc_folder],
                "appProperties": {"crc32": crc_hex},
            },
            save_payload,
        )
        snap_ids.append(s["id"])

    qs = urllib.parse.quote(f"'{acc_folder}' in parents and trashed=false")
    order = urllib.parse.quote("modifiedTime desc")
    with urllib.request.urlopen(f"{srv.base_url}/drive/v3/files?q={qs}&fields={fields}&orderBy={order}", timeout=5) as r:
        snaps = json.loads(r.read().decode("utf-8"))["files"]

    max_snapshots = 3
    newest_id = snap_ids[-1]
    to_delete = [
        s["id"] for s in snaps[max_snapshots:]
        if s["id"] not in (root_file["id"], newest_id)
    ]
    assert len(to_delete) == 2

    for fid in to_delete:
        req_del = urllib.request.Request(f"{srv.base_url}/drive/v3/files/{fid}", method="DELETE")
        with urllib.request.urlopen(req_del, timeout=5) as dr:
            assert dr.status == 204

    with urllib.request.urlopen(f"{srv.base_url}/drive/v3/files?q={qs}&fields={fields}&orderBy={order}", timeout=5) as r:
        remaining = json.loads(r.read().decode("utf-8"))["files"]

    assert len(remaining) == 3
    assert root_file["id"] not in srv.state.deleted_ids
    assert newest_id not in srv.state.deleted_ids
