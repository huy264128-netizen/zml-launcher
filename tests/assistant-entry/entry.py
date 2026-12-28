"""Exercise Linux main(), recovery from a dropped reply and an explicit retry."""

import json
import os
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
        if turn == 5:
            # Send enough of the response to distinguish a dropped stream
            # from a connection failure before the request was accepted.
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", "1024")
            self.end_headers()
            self.wfile.write(b'{"status":"completed","output":[')
            self.close_connection = True
            return
        if turn == 2:
            item = {"type": "function_call", "name": "diagnose_crash",
                    "call_id": "read", "arguments": "{}"}
        else:
            text = {1: "first answer", 3: "private reply", 6: "explicit retry"}.get(turn, "second answer")
            item = {"type": "message", "content": [{"type": "output_text", "text": text}]}
        self.respond({"status": "completed", "output": [item]})


def run(binary, language, home, server=None, theme=None):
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
        "initialized": theme is None, "language": language, "scanJavaOnStartup": False,
        "checkLauncherUpdates": False, "autoInstallJava": False, "autoUpdateJava": False,
    }))
    # Keep the production startup ranker from measuring external hosts in this fixture.
    (config / "mirrorPolicy.json").write_text('{"autoRankOnStartup":false}')
    (config / "dotMinecraft.json").write_text(json.dumps([] if theme else [{"path": str(game)}]))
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
        "ZML_TEST_LANG": language, "ZML_TEST_HOME": str(home), "QT_SCALE_FACTOR": "1.5",
    }
    if os.environ.get("ZML_VISUAL_REPORT"):
        env["ZML_VISUAL_REPORT"] = os.environ["ZML_VISUAL_REPORT"]
    if "ZML_INTEGRATION_SCREENSHOTS" in os.environ:
        env["ZML_INTEGRATION_SCREENSHOTS"] = os.environ["ZML_INTEGRATION_SCREENSHOTS"]
    if theme:
        env.update(ZML_TEST_PHASE="guide", ZML_TEST_THEME=theme)
        subprocess.run([binary], cwd=home, env=env, check=True, timeout=35)
        assert json.loads((config / "launcher.json").read_text())["initialized"]
        assert not (config / "assistant-sessions.json").exists()
        return
    env["ZML_TEST_PORT"] = str(server.server_port)
    for phase, expected in (("create", 3), ("reopen", 5), ("retry", 6)):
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
    retry = json.dumps(server.calls[5][1]["input"])
    if retry.count("lost reply") != 1 or any(text in retry for text in (*old, "saved draft", "second answer")):
        raise AssertionError("Restart replayed a previous turn or duplicated the retried draft")


if __name__ == "__main__":
    if sys.argv[3:] == ["guide"]:
        for theme in ("light", "dark"):
            with tempfile.TemporaryDirectory(prefix="zml-first-run-") as temp:
                run(Path(sys.argv[1]).resolve(), sys.argv[2], Path(temp), theme=theme)
        sys.exit(0)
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
