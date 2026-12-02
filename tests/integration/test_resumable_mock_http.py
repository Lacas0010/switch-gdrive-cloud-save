import json
import urllib.error
import urllib.request

from mock_gdrive_server import MockGDriveServer


def test_resumable_upload_end_to_end_with_503_and_partial_ack(mock_gdrive_server: MockGDriveServer):
    srv = mock_gdrive_server
    root_id = srv.state.create_folder("Switch Saves")
    payload = bytes((i * 13 + 7) % 256 for i in range(6000))  # 6000 bytes (multi-chunk)

    # Call 1 = Chunk 1 ok (2048B)
    # Call 2 = Injected HTTP 503
    # Call 3 = Probe offset -> 308 Range: bytes=0-2047
    # Call 4 = Chunk 2 retry with partial ACK (only 1000B of 2048B) -> offset=3048
    # Call 5 = Remaining bytes 3048..5095 -> 308
    # Call 6 = Tail bytes 5096..5999 -> 200 OK
    srv.state.inject_503_on_put_calls.add(2)
    srv.state.inject_partial_ack_on_put_calls[4] = 1000

    init_req = urllib.request.Request(
        f"{srv.base_url}/upload/drive/v3/files?uploadType=resumable",
        data=json.dumps({
            "name": "save_01007EF00011E000.zip",
            "parents": [root_id],
            "appProperties": {"crc32": "1234ABCD", "uncompressed_size": "16384", "source_device": "NintendoSwitch"},
        }).encode("utf-8"),
        headers={
            "Content-Type": "application/json; charset=UTF-8",
            "X-Upload-Content-Type": "application/zip",
            "X-Upload-Content-Length": str(len(payload)),
        },
        method="POST",
    )
    with urllib.request.urlopen(init_req, timeout=5) as r:
        assert r.status == 200
        session_uri = r.headers["Location"]

    chunk_size = 2048
    offset = 0
    created = None

    while offset < len(payload):
        chunk = payload[offset : offset + chunk_size]
        req = urllib.request.Request(
            session_uri,
            data=chunk,
            headers={
                "Content-Range": f"bytes {offset}-{offset + len(chunk) - 1}/{len(payload)}",
                "Content-Length": str(len(chunk)),
            },
            method="PUT",
        )
        try:
            with urllib.request.urlopen(req, timeout=5) as resp:
                if resp.status in (200, 201):
                    created = json.loads(resp.read().decode("utf-8"))
                    break
        except urllib.error.HTTPError as e:
            if e.code == 308:
                rng = e.headers.get("Range", "")
                assert rng.startswith("bytes=0-")
                offset = int(rng.split("-")[1]) + 1
                continue
            elif e.code >= 500:
                probe = urllib.request.Request(
                    session_uri,
                    data=b"",
                    headers={"Content-Range": f"bytes */{len(payload)}", "Content-Length": "0"},
                    method="PUT",
                )
                try:
                    urllib.request.urlopen(probe, timeout=5)
                except urllib.error.HTTPError as pe:
                    assert pe.code == 308
                    prng = pe.headers.get("Range", "")
                    offset = int(prng.split("-")[1]) + 1 if prng else 0
                    continue
            raise

    assert created is not None
    assert created["appProperties"]["crc32"] == "1234ABCD"
    assert srv.state.files[created["id"]]["content"] == payload
