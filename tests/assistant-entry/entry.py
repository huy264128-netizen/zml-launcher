"""Exercise the Linux launcher main() twice against one temporary profile."""

import json
import subprocess
import sys
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path


class Model(BaseHTTPRequestHandler):
    def respond(self, data):
        body = json.dumps(data).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        self.server.paths.append(self.path)
        self.respond({"data": [{"id": "fallback"}, {"id": "test-model"}]})

    def do_POST(self):
        raw = self.rfile.read(int(self.headers["Content-Length"]))
        self.server.calls.append((self.path, json.loads(raw)))
        turn = len(self.server.calls)
        if turn == 2:
            item = {"type": "function_call", "name": "diagnose_crash",
                    "call_id": "read", "arguments": "{}"}
        else:
            text = {1: "first answer", 3: "private reply"}.get(turn, "second answer")
            item = {"type": "message", "content": [{"type": "output_text", "text": text}]}
        self.respond({"status": "completed", "output": [item]})


def run(binary, language, home, server):
    config = home / "config" / "ZML Launcher"
    config.mkdir(parents=True)
    game = home / "game"
    instance = game / "instances" / "Solo"
    (instance / "zml").mkdir(parents=True)
    (instance / "logs").mkdir()
    (home / ".entry-test").touch()
    (home / "runtime").mkdir(mode=0o700)
    (home / "tmp").mkdir()
    (config / "launcher.json").write_text(json.dumps({
        "initialized": True, "language": language, "scanJavaOnStartup": False,
        "checkLauncherUpdates": False, "autoInstallJava": False, "autoUpdateJava": False,
    }))
    (config / "dotMinecraft.json").write_text(json.dumps([{"path": str(game)}]))
    (instance / "zml" / "config.json").write_text('{"minecraftVersion":"1.21","fabricVersion":"0.16"}')
    (instance / "logs" / "latest.log").write_text(
        "[main/ERROR] java.lang.OutOfMemoryError: Java heap space\nERROR --accessToken FIXTURE_SECRET\n")
    env = {
        "PATH": "/usr/bin:/bin", "LANG": "C.UTF-8", "HOME": str(home),
        "TMPDIR": str(home / "tmp"), "XDG_CONFIG_HOME": str(home / "config"),
        "XDG_CACHE_HOME": str(home / "cache"), "XDG_DATA_HOME": str(home / "data"),
        "XDG_STATE_HOME": str(home / "state"), "XDG_RUNTIME_DIR": str(home / "runtime"),
        "DBUS_SESSION_BUS_ADDRESS": f"unix:path={home}/no-session-bus",
        "DBUS_SYSTEM_BUS_ADDRESS": f"unix:path={home}/no-system-bus",
        "QT_QPA_PLATFORM": "offscreen", "QT_STYLE_OVERRIDE": "Fusion",
        "QT_IM_MODULE": "compose", "QT_IM_MODULES": "compose", "NO_PROXY": "127.0.0.1",
        "ZML_TEST_LANG": language, "ZML_TEST_HOME": str(home),
        "ZML_TEST_PORT": str(server.server_port),
    }
    for phase, expected in (("create", 3), ("reopen", 4)):
        subprocess.run([binary], cwd=home, env={**env, "ZML_TEST_PHASE": phase},
                       check=True, timeout=35)
        if len(server.calls) != expected:
            raise AssertionError(f"Unexpected number of model calls after {phase}")
        history = (config / "assistant-sessions.json").read_text()
        if any(word in history for word in ("FIXTURE_SECRET", "outOfMemory", "diagnose_crash", "private reply")):
            raise AssertionError("Private tool data persisted in a conversation")
    if not server.paths or set(server.paths) != {"/v1/models"}:
        raise AssertionError("Unexpected model discovery path")
    for path, request in server.calls:
        if path != "/v1/responses" or request["model"] != "test-model":
            raise AssertionError("Wrong model or chat endpoint")
    diagnosis = json.dumps(server.calls[2][1]["input"])
    if "outOfMemory" not in diagnosis or "FIXTURE_SECRET" in diagnosis or str(home) in diagnosis:
        raise AssertionError("Diagnostic output missing or unfiltered")
    resumed = json.dumps(server.calls[3][1]["input"])
    old = ("first launch", "first answer", "inspect failure", "private reply", "outOfMemory")
    if "saved draft" not in resumed or any(text in resumed for text in old):
        raise AssertionError("Previous conversation leaked into a new context")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="zml-entry-") as temp, \
            ThreadingHTTPServer(("127.0.0.1", 0), Model) as model:
        model.calls = []
        model.paths = []
        thread = threading.Thread(target=model.serve_forever, daemon=True)
        thread.start()
        try:
            run(Path(sys.argv[1]).resolve(), sys.argv[2], Path(temp), model)
        finally:
            model.shutdown()
            thread.join()
