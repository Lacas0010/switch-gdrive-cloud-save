"""Servidor Mock HTTP local da Google Drive API v3 para testes determinísticos sem rede externa."""

from __future__ import annotations

import datetime
import email.parser
import email.policy
import http.server
import json
import re
import threading
import time
import urllib.parse
import uuid
from typing import Any, Dict, List, Optional, Set, Tuple


def _iso_utc_now(offset_sec: int = 0) -> str:
    dt = datetime.datetime.now(datetime.timezone.utc) + datetime.timedelta(seconds=offset_sec)
    return dt.strftime("%Y-%m-%dT%H:%M:%SZ")


class MockGDriveState:
    """Estado em memória isolado por instância de MockGDriveServer."""

    def __init__(self) -> None:
        self.lock = threading.Lock()
        self.files: Dict[str, Dict[str, Any]] = {}
        self.resumable_sessions: Dict[str, Dict[str, Any]] = {}
        self.deleted_ids: List[str] = []
        self.trashed_ids: List[str] = []
        self.request_log: List[Dict[str, Any]] = []
        self.put_call_count: int = 0
        self.inject_503_on_put_calls: Set[int] = set()
        self.inject_drop_on_put_calls: Set[int] = set()
        self.inject_partial_ack_on_put_calls: Dict[int, int] = {}
        self._id_seq: int = 0
        self._ts_seq: int = 0

    def next_id(self, prefix: str = "file") -> str:
        self._id_seq += 1
        return f"{prefix}_{self._id_seq:05d}_{uuid.uuid4().hex[:6]}"

    def next_timestamp(self) -> str:
        self._ts_seq += 1
        return _iso_utc_now(self._ts_seq)

    def create_folder(self, name: str, parent_id: str = "root", trashed: bool = False) -> str:
        with self.lock:
            fid = self.next_id("fld")
            self.files[fid] = {
                "id": fid,
                "name": name,
                "mimeType": "application/vnd.google-apps.folder",
                "parents": [parent_id],
                "trashed": trashed,
                "modifiedTime": self.next_timestamp(),
                "createdTime": self.next_timestamp(),
                "size": "0",
                "appProperties": {},
                "content": b"",
            }
            return fid

    def seed_file(
        self,
        name: str,
        parent_id: str,
        content: bytes = b"PK_MOCK",
        *,
        app_properties: Optional[Dict[str, str]] = None,
        trashed: bool = False,
        modified_time: Optional[str] = None,
    ) -> str:
        with self.lock:
            fid = self.next_id("file")
            self.files[fid] = {
                "id": fid,
                "name": name,
                "mimeType": "application/zip",
                "parents": [parent_id],
                "trashed": trashed,
                "modifiedTime": modified_time or self.next_timestamp(),
                "createdTime": self.next_timestamp(),
                "size": str(len(content)),
                "appProperties": dict(app_properties or {}),
                "content": bytes(content),
            }
            return fid


def _filter_by_query(file_rec: Dict[str, Any], q: str) -> bool:
    if not q:
        return True

    if "trashed=true" in q and not file_rec.get("trashed", False):
        return False
    if "trashed=false" in q and file_rec.get("trashed", False):
        return False

    m_mime = re.search(r"mimeType='([^']+)'", q)
    if m_mime and file_rec.get("mimeType") != m_mime.group(1):
        return False

    m_name = re.search(r"name='([^']+)'", q)
    if m_name and file_rec.get("name") != m_name.group(1):
        return False

    m_parent = re.search(r"'([^']+)' in parents", q)
    if m_parent and m_parent.group(1) not in file_rec.get("parents", []):
        return False

    return True


def _serialize_file(file_rec: Dict[str, Any], fields: Optional[str]) -> Dict[str, Any]:
    out = {
        "id": file_rec["id"],
        "name": file_rec["name"],
        "mimeType": file_rec["mimeType"],
        "modifiedTime": file_rec["modifiedTime"],
        "size": file_rec["size"],
        "trashed": file_rec["trashed"],
        "parents": file_rec["parents"],
    }
    include_app_props = (not fields) or ("appProperties" in fields)
    if include_app_props and file_rec.get("appProperties"):
        out["appProperties"] = dict(file_rec["appProperties"])
    return out


def _parse_multipart_related(content_type: str, body: bytes) -> Tuple[Dict[str, Any], bytes]:
    m_bound = re.search(r'boundary="?([^";\s]+)"?', content_type)
    if not m_bound:
        raise ValueError("Missing multipart boundary")
    boundary = m_bound.group(1).encode("ascii")
    delimiter = b"--" + boundary
    parts = body.split(delimiter)

    meta: Dict[str, Any] = {}
    payload = b""
    for part in parts:
        if not part or part.startswith(b"--"):
            continue
        sep_idx = part.find(b"\r\n\r\n")
        sep_len = 4
        if sep_idx < 0:
            sep_idx = part.find(b"\n\n")
            sep_len = 2
        if sep_idx < 0:
            continue
        hdr_bytes = part[:sep_idx].decode("utf-8", errors="replace")
        part_body = part[sep_idx + sep_len :]
        if part_body.endswith(b"\r\n"):
            part_body = part_body[:-2]
        elif part_body.endswith(b"\n"):
            part_body = part_body[:-1]

        if "application/json" in hdr_bytes:
            meta = json.loads(part_body.decode("utf-8"))
        elif "application/zip" in hdr_bytes or "application/octet-stream" in hdr_bytes:
            payload = part_body

    return meta, payload


class _MockDriveHandler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    @property
    def state(self) -> MockGDriveState:
        return self.server.state  # type: ignore[attr-defined]

    @property
    def base_url(self) -> str:
        host, port = self.server.server_address[:2]
        return f"http://{host}:{port}"

    def log_message(self, format: str, *args: Any) -> None:
        return

    def _read_body(self) -> bytes:
        raw_len = self.headers.get("Content-Length")
        if not raw_len:
            return b""
        n = int(raw_len)
        return self.rfile.read(n) if n > 0 else b""

    def _send_json(self, status: int, obj: Any, extra_headers: Optional[Dict[str, str]] = None) -> None:
        body = json.dumps(obj).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=UTF-8")
        self.send_header("Content-Length", str(len(body)))
        if extra_headers:
            for k, v in extra_headers.items():
                self.send_header(k, v)
        self.end_headers()
        if body:
            self.wfile.write(body)

    def _send_bytes(self, status: int, data: bytes, content_type: str = "application/octet-stream") -> None:
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        if data:
            self.wfile.write(data)

    def _send_empty(self, status: int, extra_headers: Optional[Dict[str, str]] = None) -> None:
        self.send_response(status)
        self.send_header("Content-Length", "0")
        if extra_headers:
            for k, v in extra_headers.items():
                self.send_header(k, v)
        self.end_headers()

    def do_GET(self) -> None:
        parsed = urllib.parse.urlparse(self.path)
        qs = urllib.parse.parse_qs(parsed.query)
        self.state.request_log.append({"method": "GET", "path": parsed.path, "query": parsed.query})

        if parsed.path == "/drive/v3/about":
            self._send_json(200, {"user": {"displayName": "Switch Mock User", "emailAddress": "switch@mock.local"}})
            return

        if parsed.path == "/drive/v3/files":
            q = qs.get("q", [""])[0]
            fields = qs.get("fields", [""])[0]
            order_by = qs.get("orderBy", [""])[0]
            raw_ps = qs.get("pageSize", ["1000"])[0]
            page_size = max(1, int(raw_ps)) if raw_ps.isdigit() else 1000
            raw_pt = qs.get("pageToken", ["0"])[0]
            offset = max(0, int(raw_pt)) if raw_pt.isdigit() else 0

            with self.state.lock:
                items = [
                    rec for rec in self.state.files.values() if _filter_by_query(rec, q)
                ]
                if "modifiedTime desc" in order_by:
                    items.sort(key=lambda r: r["modifiedTime"], reverse=True)
                elif "createdTime" in order_by:
                    items.sort(key=lambda r: r["createdTime"])
                page_items = items[offset : offset + page_size]
                serialized = [_serialize_file(rec, fields) for rec in page_items]
                payload_resp: Dict[str, Any] = {"files": serialized}
                if offset + page_size < len(items):
                    payload_resp["nextPageToken"] = str(offset + page_size)
            self._send_json(200, payload_resp)
            return

        if parsed.path.startswith("/drive/v3/files/"):
            fid = parsed.path[len("/drive/v3/files/") :]
            alt = qs.get("alt", [""])[0]
            with self.state.lock:
                rec = self.state.files.get(fid)
                if not rec:
                    self._send_json(404, {"error": {"code": 404, "message": "File not found"}})
                    return
                if alt == "media":
                    data = rec["content"]
                    self._send_bytes(200, data, "application/zip")
                else:
                    self._send_json(200, _serialize_file(rec, qs.get("fields", [""])[0]))
            return

        self._send_json(404, {"error": "Unknown GET endpoint"})

    def do_POST(self) -> None:
        parsed = urllib.parse.urlparse(self.path)
        qs = urllib.parse.parse_qs(parsed.query)
        body = self._read_body()
        self.state.request_log.append({"method": "POST", "path": parsed.path, "query": parsed.query})

        if parsed.path == "/oauth2/token":
            self._send_json(
                200,
                {
                    "access_token": "mock_access_token_fresh",
                    "expires_in": 3600,
                    "token_type": "Bearer",
                },
            )
            return

        if parsed.path == "/drive/v3/files":
            meta = json.loads(body.decode("utf-8")) if body else {}
            with self.state.lock:
                fid = self.state.next_id("fld" if meta.get("mimeType") == "application/vnd.google-apps.folder" else "file")
                self.state.files[fid] = {
                    "id": fid,
                    "name": meta.get("name", "untitled"),
                    "mimeType": meta.get("mimeType", "application/octet-stream"),
                    "parents": meta.get("parents", ["root"]),
                    "trashed": bool(meta.get("trashed", False)),
                    "modifiedTime": self.state.next_timestamp(),
                    "createdTime": self.state.next_timestamp(),
                    "size": "0",
                    "appProperties": dict(meta.get("appProperties", {})),
                    "content": b"",
                }
                res = _serialize_file(self.state.files[fid], None)
            self._send_json(200, res)
            return

        if parsed.path == "/upload/drive/v3/files":
            upload_type = qs.get("uploadType", [""])[0]
            if upload_type == "resumable":
                self._handle_resumable_init(None, body)
                return
            if upload_type == "multipart":
                meta, payload = _parse_multipart_related(self.headers.get("Content-Type", ""), body)
                with self.state.lock:
                    fid = self.state.next_id("file")
                    self.state.files[fid] = {
                        "id": fid,
                        "name": meta.get("name", "upload.zip"),
                        "mimeType": "application/zip",
                        "parents": meta.get("parents", ["root"]),
                        "trashed": False,
                        "modifiedTime": self.state.next_timestamp(),
                        "createdTime": self.state.next_timestamp(),
                        "size": str(len(payload)),
                        "appProperties": dict(meta.get("appProperties", {})),
                        "content": payload,
                    }
                    res = _serialize_file(self.state.files[fid], None)
                self._send_json(200, res)
                return

        self._send_json(400, {"error": "Unsupported POST request"})

    def do_PATCH(self) -> None:
        parsed = urllib.parse.urlparse(self.path)
        qs = urllib.parse.parse_qs(parsed.query)
        body = self._read_body()
        self.state.request_log.append({"method": "PATCH", "path": parsed.path, "query": parsed.query})

        if parsed.path.startswith("/upload/drive/v3/files/"):
            fid = parsed.path[len("/upload/drive/v3/files/") :]
            upload_type = qs.get("uploadType", [""])[0]
            if upload_type == "resumable":
                self._handle_resumable_init(fid, body)
                return
            if upload_type == "multipart":
                meta, payload = _parse_multipart_related(self.headers.get("Content-Type", ""), body)
                with self.state.lock:
                    rec = self.state.files.get(fid)
                    if not rec:
                        self._send_json(404, {"error": "File not found"})
                        return
                    if "name" in meta:
                        rec["name"] = meta["name"]
                    if "appProperties" in meta:
                        rec["appProperties"] = dict(meta["appProperties"])
                    rec["content"] = payload
                    rec["size"] = str(len(payload))
                    rec["modifiedTime"] = self.state.next_timestamp()
                    res = _serialize_file(rec, None)
                self._send_json(200, res)
                return
            if upload_type == "media":
                with self.state.lock:
                    rec = self.state.files.get(fid)
                    if not rec:
                        self._send_json(404, {"error": "File not found"})
                        return
                    rec["content"] = body
                    rec["size"] = str(len(body))
                    rec["modifiedTime"] = self.state.next_timestamp()
                    res = _serialize_file(rec, None)
                self._send_json(200, res)
                return

        if parsed.path.startswith("/drive/v3/files/"):
            fid = parsed.path[len("/drive/v3/files/") :]
            patch = json.loads(body.decode("utf-8")) if body else {}
            with self.state.lock:
                rec = self.state.files.get(fid)
                if not rec:
                    self._send_json(404, {"error": "File not found"})
                    return
                for key in ("name", "trashed"):
                    if key in patch:
                        rec[key] = patch[key]
                if patch.get("trashed") is True and fid not in self.state.trashed_ids:
                    self.state.trashed_ids.append(fid)
                if "appProperties" in patch:
                    rec["appProperties"] = dict(patch["appProperties"])
                rec["modifiedTime"] = self.state.next_timestamp()
                res = _serialize_file(rec, None)
            self._send_json(200, res)
            return

        self._send_json(400, {"error": "Unsupported PATCH request"})

    def do_PUT(self) -> None:
        parsed = urllib.parse.urlparse(self.path)
        body = self._read_body()
        self.state.request_log.append({"method": "PUT", "path": parsed.path, "query": parsed.query})

        if not parsed.path.startswith("/upload/resumable/"):
            self._send_json(404, {"error": "Invalid resumable session URI"})
            return

        sid = parsed.path[len("/upload/resumable/") :]
        with self.state.lock:
            self.state.put_call_count += 1
            call_no = self.state.put_call_count

            if call_no in self.state.inject_drop_on_put_calls:
                self.state.inject_drop_on_put_calls.discard(call_no)
                self.close_connection = True
                return

            if call_no in self.state.inject_503_on_put_calls:
                self.state.inject_503_on_put_calls.discard(call_no)
                self._send_json(503, {"error": {"code": 503, "message": "Transient backend unavailable"}})
                return

            sess = self.state.resumable_sessions.get(sid)
            if not sess:
                self._send_json(404, {"error": "Session expired"})
                return

            content_range = self.headers.get("Content-Range", "")
            # Consulta de offset atual (PUT Content-Range: bytes */<total>)
            m_probe = re.match(r"bytes\s+\*/(\d+)$", content_range.strip())
            if m_probe and len(body) == 0:
                received = len(sess["buffer"])
                hdrs = {"Range": f"bytes=0-{received - 1}"} if received > 0 else None
                self._send_empty(308, hdrs)
                return

            m_range = re.match(r"bytes\s+(\d+)-(\d+)/(\d+)$", content_range.strip())
            if not m_range:
                self._send_json(400, {"error": f"Invalid Content-Range: {content_range}"})
                return

            start = int(m_range.group(1))
            end = int(m_range.group(2))
            total = int(m_range.group(3))
            expected_chunk_len = end - start + 1
            if len(body) != expected_chunk_len or start > len(sess["buffer"]):
                self._send_json(400, {"error": "Range/body mismatch"})
                return

            partial_ack = self.state.inject_partial_ack_on_put_calls.pop(call_no, None)
            accepted = body[:partial_ack] if (partial_ack is not None and partial_ack < len(body)) else body
            new_end = start + len(accepted)

            buf: bytearray = sess["buffer"]
            if new_end > len(buf):
                buf.extend(b"\x00" * (new_end - len(buf)))
            buf[start:new_end] = accepted

            if len(buf) < total:
                hdrs = {"Range": f"bytes=0-{len(buf) - 1}"} if len(buf) > 0 else None
                self._send_empty(308, hdrs)
                return

            # Upload 100% concluído -> materializa no Drive
            payload = bytes(buf)
            meta = sess["meta"]
            target_fid = sess["target_file_id"]
            if target_fid and target_fid in self.state.files:
                rec = self.state.files[target_fid]
                if "name" in meta:
                    rec["name"] = meta["name"]
                if "appProperties" in meta:
                    rec["appProperties"] = dict(meta["appProperties"])
                rec["content"] = payload
                rec["size"] = str(len(payload))
                rec["modifiedTime"] = self.state.next_timestamp()
                fid = target_fid
            else:
                fid = self.state.next_id("file")
                self.state.files[fid] = {
                    "id": fid,
                    "name": meta.get("name", "resumable.zip"),
                    "mimeType": "application/zip",
                    "parents": meta.get("parents", ["root"]),
                    "trashed": False,
                    "modifiedTime": self.state.next_timestamp(),
                    "createdTime": self.state.next_timestamp(),
                    "size": str(len(payload)),
                    "appProperties": dict(meta.get("appProperties", {})),
                    "content": payload,
                }
            res = _serialize_file(self.state.files[fid], None)
            del self.state.resumable_sessions[sid]

        self._send_json(200, res)

    def do_DELETE(self) -> None:
        parsed = urllib.parse.urlparse(self.path)
        self.state.request_log.append({"method": "DELETE", "path": parsed.path, "query": parsed.query})
        if parsed.path.startswith("/drive/v3/files/"):
            fid = parsed.path[len("/drive/v3/files/") :]
            with self.state.lock:
                if fid not in self.state.files:
                    self._send_json(404, {"error": "File not found"})
                    return
                del self.state.files[fid]
                self.state.deleted_ids.append(fid)
            self._send_empty(204)
            return
        self._send_json(404, {"error": "Unknown DELETE endpoint"})

    def _handle_resumable_init(self, target_file_id: Optional[str], body: bytes) -> None:
        meta = json.loads(body.decode("utf-8")) if body else {}
        total_len = int(self.headers.get("X-Upload-Content-Length", "0"))
        with self.state.lock:
            sid = self.state.next_id("sess")
            self.state.resumable_sessions[sid] = {
                "target_file_id": target_file_id,
                "meta": meta,
                "expected_length": total_len,
                "buffer": bytearray(),
            }
        location = f"{self.base_url}/upload/resumable/{sid}"
        self._send_empty(200, {"Location": location})


class MockGDriveServer:
    """Wrapper com context manager para o servidor HTTP local do Drive v3."""

    def __init__(self) -> None:
        self.state = MockGDriveState()
        self._httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), _MockDriveHandler)
        self._httpd.state = self.state  # type: ignore[attr-defined]
        self._thread = threading.Thread(target=self._httpd.serve_forever, daemon=True)

    @property
    def base_url(self) -> str:
        host, port = self._httpd.server_address[:2]
        return f"http://{host}:{port}"

    def start(self) -> "MockGDriveServer":
        self._thread.start()
        return self

    def stop(self) -> None:
        self._httpd.shutdown()
        self._httpd.server_close()
        self._thread.join(timeout=2.0)

    def __enter__(self) -> "MockGDriveServer":
        return self.start()

    def __exit__(self, exc_type: Any, exc: Any, tb: Any) -> None:
        self.stop()
