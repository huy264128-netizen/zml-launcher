"""Run the automation client against the existing cloud tests' loopback DAV service."""

import http.server
import os
import pathlib
import ssl
import subprocess
import sys
import tempfile
import threading

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "cloud"))
import webdav


def main():
    with tempfile.TemporaryDirectory(prefix="zml-automation-webdav-") as tmp:
        home = pathlib.Path(tmp)
        cert, private = home / "server.crt", home / "server.key"
        control = home / "interrupt"
        control.write_text("")
        webdav.Dav.failure = control
        env = dict(HOME=tmp, XDG_DATA_HOME=tmp, XDG_CONFIG_HOME=tmp, XDG_RUNTIME_DIR=tmp,
                   XDG_CURRENT_DESKTOP="GNOME", PATH=os.environ["PATH"], QT_QPA_PLATFORM="offscreen",
                   QT_STYLE_OVERRIDE="Fusion", ZML_AUTOMATION_CA=str(cert),
                   ZML_AUTOMATION_CONTROL=str(control))
        subprocess.run([sys.argv[2], "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                        "-subj", "/CN=127.0.0.1", "-addext", "subjectAltName=IP:127.0.0.1",
                        "-keyout", str(private), "-out", str(cert)], env=env, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        tls.load_cert_chain(cert, private)
        with http.server.ThreadingHTTPServer(("127.0.0.1", 0), webdav.Dav) as server:
            server.socket = tls.wrap_socket(server.socket, server_side=True)
            env["ZML_AUTOMATION_URL"] = f"https://127.0.0.1:{server.server_port}/dav/"
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()
            try:
                subprocess.run(["dbus-run-session", "--", "sh", "-ec", """
                    printf test-only | gnome-keyring-daemon --unlock --components=secrets --control-directory="$HOME"
                    exec "$@"
                """, "sh", sys.argv[1], "webDavSession"], env=env, timeout=100, check=True)
            finally:
                server.shutdown()
                thread.join()
        assert all(webdav.calls[method] for method in ("OPTIONS", "PROPFIND", "GET", "PUT", "MKCOL"))
        assert webdav.faults["pause"] and webdav.faults["PUT"]
        print("Loopback requests", dict(webdav.calls), "interrupted", dict(webdav.faults))


if __name__ == "__main__":
    main()
