import json
import urllib.error
import urllib.parse
import urllib.request

from mock_gdrive_server import MockGDriveServer


def _http_json(method: str, url: str, payload: dict | None = None) -> tuple[int, dict, dict]:
    data = json.dumps(payload).encode("utf-8") if payload is not None else None
    headers = {"Content-Type": "application/json; charset=UTF-8"} if data is not None else {}
    req = urllib.request.Request(url, data=data, headers=headers, method=method)
    with urllib.request.urlopen(req, timeout=5) as resp:
        raw = resp.read()
        return resp.status, dict(resp.headers), json.loads(raw.decode("utf-8")) if raw else {}


def test_mock_drive_server_app_properties_list_and_delete(mock_gdrive_server: MockGDriveServer):
    srv = mock_gdrive_server
    root_id = srv.state.create_folder("Switch Saves")
    snap_id = srv.state.seed_file(
        "0100F2C0115B6000_ACC_1796150000_DEADBEEF.zip",
        root_id,
        b"ZIPDATA",
        app_properties={"crc32": "DEADBEEF", "uncompressed_size": "2048", "source_device": "NintendoSwitch"},
    )

    q = urllib.parse.quote(f"'{root_id}' in parents and trashed=false")
    fields = urllib.parse.quote("files(id,name,modifiedTime,size,appProperties)")
    status, _, body = _http_json("GET", f"{srv.base_url}/drive/v3/files?q={q}&fields={fields}")
    assert status == 200
    assert len(body["files"]) == 1
    assert body["files"][0]["appProperties"]["crc32"] == "DEADBEEF"
    assert body["files"][0]["appProperties"]["uncompressed_size"] == "2048"

    req_del = urllib.request.Request(f"{srv.base_url}/drive/v3/files/{snap_id}", method="DELETE")
    with urllib.request.urlopen(req_del, timeout=5) as resp:
        assert resp.status == 204
    assert snap_id in srv.state.deleted_ids

    _, _, body_after = _http_json("GET", f"{srv.base_url}/drive/v3/files?q={q}&fields={fields}")
    assert body_after["files"] == []


def test_mock_drive_server_resumable_308_and_503_recovery(mock_gdrive_server: MockGDriveServer):
    srv = mock_gdrive_server
    root_id = srv.state.create_folder("Switch Saves")
    payload = b"A" * 1024 + b"B" * 1024 + b"C" * 512  # 2560 bytes

    # Injeta falha HTTP 503 na 2a tentativa de PUT (2o chunk)
    srv.state.inject_503_on_put_calls.add(2)

    init_req = urllib.request.Request(
        f"{srv.base_url}/upload/drive/v3/files?uploadType=resumable",
        data=json.dumps({
            "name": "save_0100F2C0115B6000.zip",
            "parents": [root_id],
            "appProperties": {"crc32": "CAFEBABE", "uncompressed_size": "4096"},
        }).encode("utf-8"),
        headers={
            "Content-Type": "application/json; charset=UTF-8",
            "X-Upload-Content-Type": "application/zip",
            "X-Upload-Content-Length": str(len(payload)),
        },
        method="POST",
    )
    with urllib.request.urlopen(init_req, timeout=5) as resp:
        assert resp.status == 200
        session_uri = resp.headers["Location"]

    def put_chunk(start: int, chunk: bytes) -> tuple[int, dict, str]:
        end = start + len(chunk) - 1
        req = urllib.request.Request(
            session_uri,
            data=chunk,
            headers={
                "Content-Range": f"bytes {start}-{end}/{len(payload)}",
                "Content-Length": str(len(chunk)),
            },
            method="PUT",
        )
        try:
            with urllib.request.urlopen(req, timeout=5) as r:
                return r.status, dict(r.headers), r.read().decode("utf-8")
        except urllib.error.HTTPError as e:
            return e.code, dict(e.headers), e.read().decode("utf-8")

    # Chunk 1: bytes 0-1023 -> 308
    st, hdrs, _ = put_chunk(0, payload[:1024])
    assert st == 308
    assert hdrs["Range"] == "bytes=0-1023"

    # Chunk 2: falha HTTP 503 simulada -> sonda offset real -> recupera
    st, _, _ = put_chunk(1024, payload[1024:2048])
    assert st == 503

    probe_req = urllib.request.Request(
        session_uri,
        data=b"",
        headers={"Content-Range": f"bytes */{len(payload)}", "Content-Length": "0"},
        method="PUT",
    )
    try:
        urllib.request.urlopen(probe_req, timeout=5)
        assert False, "Expected 308 on probe"
    except urllib.error.HTTPError as e:
        assert e.code == 308
        assert e.headers["Range"] == "bytes=0-1023"

    # Reenvia Chunk 2 e Chunk 3 -> 200 OK
    st, hdrs, _ = put_chunk(1024, payload[1024:2048])
    assert st == 308
    assert hdrs["Range"] == "bytes=0-2047"

    st, _, raw = put_chunk(2048, payload[2048:])
    assert st == 200
    created = json.loads(raw)
    assert created["appProperties"]["crc32"] == "CAFEBABE"
    assert srv.state.files[created["id"]]["content"] == payload
