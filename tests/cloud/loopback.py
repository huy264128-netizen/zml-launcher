"""Start the test runner with a loopback TLS server and a private Secret Service."""

import http.server
import os
import pathlib
import socket
import ssl
import subprocess
import sys
import tempfile
import threading


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        pass

    def interrupted(self, name, faults):
        command = self.command + " " + name
        control = self.failure.read_text()
        if control == "pause " + command:
            faults["pause"] += 1
            self.failure.write_text("waiting")
            self.connection.settimeout(5)
            try:
                self.connection.recv(1)
            except OSError:
                pass
        elif control == command:
            faults[self.command] += 1
            self.connection.shutdown(socket.SHUT_RDWR)
        else:
            return False
        self.close_connection = True
        return True

    def send(self, status, body=b"", **headers):
        self.send_response(status)
        for name, value in headers.items():
            self.send_header(name, value)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


def run(handler, provider, endpoint, *additional_tests):
    tests = ["roundTrip", "conflict", "mods", "interruption", "dialog", "successiveManifests",
             "rollbackLocalChanges", "worldResources", "cancelTransfer", *additional_tests]
    with tempfile.TemporaryDirectory(prefix="zml-sync-") as tmp:
        home = pathlib.Path(tmp)
        cert, private, failure = home / "server.crt", home / "server.key", home / "failure"
        failure.write_text("")
        env = dict(HOME=tmp, XDG_DATA_HOME=tmp, XDG_CONFIG_HOME=tmp, XDG_RUNTIME_DIR=tmp,
                   XDG_CURRENT_DESKTOP="GNOME", PATH=os.environ["PATH"], QT_QPA_PLATFORM="offscreen",
                   QT_STYLE_OVERRIDE="Fusion",
                   ZML_SYNC_TEST_CA=str(cert), ZML_SYNC_TEST_CONTROL=str(failure))
        env[f"ZML_SYNC_TEST_{provider}"] = "isolated"
        handler.failure = failure
        subprocess.run([sys.argv[2], "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                        "-subj", "/CN=127.0.0.1", "-addext", "subjectAltName=IP:127.0.0.1",
                        "-keyout", str(private), "-out", str(cert)], env=env, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        tls.load_cert_chain(cert, private)
        with http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler) as server:
            server.socket = tls.wrap_socket(server.socket, server_side=True)
            env["ZML_SYNC_TEST_URL"] = f"https://127.0.0.1:{server.server_port}{endpoint}"
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()
            try:
                subprocess.run(["dbus-run-session", "--", "sh", "-ec", """
                    printf test-only | gnome-keyring-daemon --unlock --components=secrets --control-directory="$HOME"
                    exec "$@"
                """, "sh", sys.argv[1], *tests], env=env, timeout=120, check=True)
            finally:
                server.shutdown()
                thread.join()
