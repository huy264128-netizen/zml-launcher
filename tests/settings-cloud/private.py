"""WebDAV/S3 probes only. All secrets, TLS material and D-Bus services are disposable."""
import base64
import http.server
import os
import pathlib
import ssl
import subprocess
import sys
import tempfile
import threading
import urllib.parse


class MockStorage(http.server.BaseHTTPRequestHandler):
    calls = []

    def log_message(self, *args):
        pass

    def parse_request(self):
        if not super().parse_request():
            return False
        self.calls.append(self.command)
        return True

    def reply(self, code, body=b"", **headers):
        self.send_response(code)
        for key, value in headers.items():
            self.send_header(key, value)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def dav(self):
        expected = base64.b64encode(b"mock-user:fixture-password").decode()
        return self.path == "/dav/" and self.headers.get("Authorization") == "Basic " + expected

    def do_OPTIONS(self):
        if not self.dav():
            return self.reply(403, b"denied-response")
        self.reply(200, Allow="OPTIONS, PROPFIND, GET, PUT, DELETE, MKCOL")

    def do_PROPFIND(self):
        if not self.dav() or self.headers.get("Depth") != "0":
            return self.reply(403)
        self.rfile.read(int(self.headers.get("Content-Length", 0)))
        self.reply(207, b"""<multistatus xmlns="DAV:"><response><href>/dav/</href>
          <propstat><prop><resourcetype><collection/></resourcetype>
          <current-user-privilege-set><privilege><read/></privilege></current-user-privilege-set>
          <quota-available-bytes>2048</quota-available-bytes>
          </prop><status>HTTP/1.1 200 OK</status></propstat></response></multistatus>""")

    def do_GET(self):
        url = urllib.parse.urlsplit(self.path)
        if (url.path != "/bucket"
                or urllib.parse.parse_qs(url.query) != {"list-type": ["2"], "max-keys": ["1"]}
                or "Credential=fixture-id/" not in self.headers.get("Authorization", "")):
            return self.reply(403)
        self.reply(200, b"<ListBucketResult><Name>bucket</Name></ListBucketResult>")


with tempfile.TemporaryDirectory(prefix="zml-cloud-settings-") as tmp:
    home = pathlib.Path(tmp)
    cert, private = home / "server.crt", home / "server.key"
    env = dict(PATH=os.environ["PATH"], HOME=tmp, XDG_RUNTIME_DIR=tmp, XDG_CONFIG_HOME=tmp,
               XDG_CACHE_HOME=tmp, XDG_DATA_HOME=tmp, XDG_CURRENT_DESKTOP="GNOME",
               QT_QPA_PLATFORM="offscreen", QT_STYLE_OVERRIDE="Fusion", ZML_CLOUD_TEST_CA=str(cert))
    subprocess.run([sys.argv[2], "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                    "-subj", "/CN=127.0.0.1", "-addext", "subjectAltName=IP:127.0.0.1",
                    "-keyout", str(private), "-out", str(cert)], env=env, check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    tls.load_cert_chain(cert, private)
    with http.server.ThreadingHTTPServer(("127.0.0.1", 0), MockStorage) as server:
        server.socket = tls.wrap_socket(server.socket, server_side=True)
        env["ZML_CLOUD_TEST_URL"] = f"https://127.0.0.1:{server.server_port}"
        worker = threading.Thread(target=server.serve_forever, daemon=True)
        worker.start()
        try:
            subprocess.run(["dbus-run-session", "--", "sh", "-ec", """
                printf test-only | gnome-keyring-daemon --unlock --components=secrets --control-directory="$HOME"
                exec "$1" privateKeychainAndLoopback
            """, "sh", sys.argv[1]], env=env, timeout=45, check=True)
            expected = ["OPTIONS", "PROPFIND", "OPTIONS", "GET", "OPTIONS", "PROPFIND", "GET"]
            if MockStorage.calls != expected:
                raise AssertionError("Unexpected probe sequence")
        finally:
            server.shutdown()
            worker.join()
