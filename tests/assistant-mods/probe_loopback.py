"""Restart the production manifest reader against one mutable loopback URL."""

import hashlib
import io
import json
import re
import subprocess
import sys
import tempfile
import threading
import zipfile
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path


def archive(dependency):
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w", compression=zipfile.ZIP_STORED) as jar:
        jar.writestr("fabric.mod.json", json.dumps({
            "schemaVersion": 1, "id": "parent", "version": "2.0",
            "depends": {dependency: "1.x"},
        }))
        for number in range(150):
            jar.writestr(f"data/{number}", b"x" * 80)
    return buf.getvalue()


class Endpoint(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        span = re.fullmatch(r"bytes=(\d+)-(\d+)", self.headers.get("Range", ""))
        if (not span or self.path != "/same.jar" or
                self.headers.get("Accept-Encoding") != "identity"):
            self.send_error(400)
            return
        first, last = map(int, span.groups())
        body, tag = self.server.variant
        if self.server.switch and not self.server.calls:
            body, tag = self.server.switch
        self.server.calls.append((first, last, tag))
        if not 0 <= first <= last < len(body):
            self.send_error(416)
            return
        self.send_response(206)
        self.send_header("Content-Range", f"bytes {first}-{last}/{len(body)}")
        self.send_header("Content-Length", str(last - first + 1))
        self.send_header("ETag", tag)
        self.end_headers()
        self.wfile.write(body[first:last + 1])


def exercise(home, server):
    (home / ".zml-probe-test").touch()
    env = {"HOME": str(home), "XDG_CACHE_HOME": str(home / "cache"),
           "TMPDIR": str(home), "PATH": "/usr/bin:/bin", "LANG": "C.UTF-8",
           "NO_PROXY": "127.0.0.1", "no_proxy": "127.0.0.1"}
    old = archive("dep_a"), '"build-a"'
    new = archive("dep_b"), '"build-b"'
    assert len(old[0]) == len(new[0])

    def restart(variant, expected, *, first=None, digest=True, local=b"", cached=False):
        server.variant, server.switch, server.calls = variant, first, []
        key = hashlib.sha512(variant[0]).hexdigest() if digest else "-"
        proc = subprocess.run([sys.argv[1], str(server.server_port), key],
                              input=local, capture_output=True, check=True,
                              env=env, cwd=home, timeout=10)
        result = json.loads(proc.stdout)
        if first:
            # Only byte 0 came from A. It is identical in both files, so CRC
            # alone cannot detect this change of representation.
            assert result == {"ok": False}, result
            assert server.calls[0] == (0, 0, old[1]) and server.calls[1][2] == new[1]
            return
        assert result == {"ok": True, "dependencies": [expected], "local": bool(local)}, result
        if cached or local:
            assert not server.calls, server.calls
        else:
            assert len(server.calls) >= 3, server.calls
            assert sum(b - a + 1 for a, b, _ in server.calls) < len(variant[0])

    restart(old, "dep_a")
    restart(old, "dep_a", cached=True)
    restart(new, None, first=old)
    restart(new, "dep_b")
    restart(new, "dep_b", cached=True)
    restart(new, "dep_b", local=new[0])
    restart(old, "dep_a", digest=False)
    restart(new, "dep_b", digest=False)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="zml-probe-") as temporary, \
            HTTPServer(("127.0.0.1", 0), Endpoint) as api:
        thread = threading.Thread(target=api.serve_forever, daemon=True)
        thread.start()
        try:
            exercise(Path(temporary), api)
        finally:
            api.shutdown()
            thread.join()
