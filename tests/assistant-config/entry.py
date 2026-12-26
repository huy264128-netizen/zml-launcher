"""Drive the production Linux main() three times with a private XDG profile and a loopback model."""
import hashlib
import json
import subprocess
import sys
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

JSON = b'{"video":{"distance":8},"other":"not-for-model"}\n'
TOML = b"[graphics]\r\nbloom = false # retained\r\n"
JSON_PATH = "config/display.json"
TOML_PATH = "defaultconfigs/visual.toml"
JOURNAL = "zml/assistant-config-undo.json"
CHANGES = [
    json.dumps([JSON_PATH, "json", hashlib.sha256(JSON).hexdigest(), "video.distance", "integer", 8, 12]),
    json.dumps([TOML_PATH, "toml", hashlib.sha256(TOML).hexdigest(), "graphics.bloom", "bool", False, True]),
]


def call(name, ident, args):
    return {"type": "function_call", "name": name, "call_id": ident, "arguments": json.dumps(args)}


def text(answer):
    return {"type": "message", "content": [{"type": "output_text", "text": answer}]}


def last_result(request):
    message = request["input"][-1]
    assert message["type"] == "function_call_output"
    return message["call_id"], json.loads(message["output"])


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
        self.respond({"data": [{"id": "fallback"}, {"id": "config-model"}]})

    def do_POST(self):
        request = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        self.server.calls.append((self.path, request))
        index = len(self.server.calls) - 1
        script = self.server.script
        if index >= len(script):
            item = text("unexpected request")
        elif script[index] == "restore":
            _, result = last_result(request)
            item = call("config_batch", "restore", {"action": "undo", "undoRef": result.get("undoRef", "")})
        elif script[index] == "drop":
            # The batch is already published. Disconnect before the model's
            # summary and verify that neither the UI nor restart replays it.
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", "1024")
            self.end_headers()
            self.wfile.write(b'{"status":"completed","output":[')
            self.close_connection = True
            return
        else:
            item = script[index]
        self.respond({"status": "completed", "output": [item]})


def run(binary, language, home, model):
    profile = home / "config" / "ZML Launcher"
    profile.mkdir(parents=True)
    (home / ".config-fixture").touch()
    (home / "tmp").mkdir()
    (home / "runtime").mkdir(mode=0o700)
    game = home / "game"
    solo = game / "instances" / "Solo"
    other = game / "instances" / "Other"
    (profile / "launcher.json").write_text(json.dumps({
        "initialized": True, "language": language, "scanJavaOnStartup": False,
        "checkLauncherUpdates": False, "autoInstallJava": False, "autoUpdateJava": False,
    }))
    # Keep the production startup ranker from measuring external hosts in this fixture.
    (profile / "mirrorPolicy.json").write_text('{"autoRankOnStartup":false}')
    (profile / "dotMinecraft.json").write_text(json.dumps([{"path": str(game)}]))
    (game / "zml").mkdir(parents=True)
    (game / "zml/instanceSelection.json").write_text('{"selectedInstance":"Solo"}')
    for instance in (solo, other):
        for folder in ("config", "defaultconfigs", "zml"):
            (instance / folder).mkdir(parents=True)
        (instance / "zml/config.json").write_text('{"minecraftVersion":"1.21","fabricVersion":"0.16"}')
        (instance / JSON_PATH).write_bytes(JSON)
        (instance / TOML_PATH).write_bytes(TOML)
    env = {
        "PATH": "/usr/bin:/bin", "LANG": "C.UTF-8", "HOME": str(home),
        "TMPDIR": str(home / "tmp"), "XDG_CONFIG_HOME": str(home / "config"),
        "XDG_CACHE_HOME": str(home / "cache"), "XDG_DATA_HOME": str(home / "data"),
        "XDG_STATE_HOME": str(home / "state"), "XDG_RUNTIME_DIR": str(home / "runtime"),
        "DBUS_SESSION_BUS_ADDRESS": f"unix:path={home}/no-session-bus",
        "DBUS_SYSTEM_BUS_ADDRESS": f"unix:path={home}/no-system-bus",
        "QT_QPA_PLATFORM": "offscreen", "QT_STYLE_OVERRIDE": "Fusion",
        "QT_IM_MODULE": "compose", "QT_IM_MODULES": "compose", "NO_PROXY": "127.0.0.1",
        "ZML_TEST_HOME": str(home), "ZML_TEST_PORT": str(model.server_port), "ZML_TEST_LANG": language,
    }
    for phase, expected in (("create", 14), ("reopen", 19), ("local", 19)):
        requests = len(model.paths)
        subprocess.run([binary], cwd=home, env={**env, "ZML_TEST_PHASE": phase}, check=True, timeout=45)
        assert len(model.calls) == expected, "Unexpected model request count"
        assert (other / JSON_PATH).read_bytes() == JSON
        assert (other / TOML_PATH).read_bytes() == TOML
        assert not (other / JOURNAL).exists()
        if phase != "local":
            saved = (solo / JOURNAL).read_text()
            assert "not-for-model" not in saved and str(home) not in saved
            assert (solo / JSON_PATH).read_bytes() == JSON.replace(b":8", b":12")
            assert (solo / TOML_PATH).read_bytes() == TOML.replace(b"false", b"true")
        else:
            assert len(model.paths) == requests, "Local undo requested a model list"
            assert not (solo / JOURNAL).exists()
            assert (solo / JSON_PATH).read_bytes() == JSON
            assert (solo / TOML_PATH).read_bytes() == TOML
    assert model.paths and set(model.paths) == {"/v1/models"}
    for path, request in model.calls:
        assert path == "/v1/responses" and request["model"] == "config-model"
        assert {"config_values", "config_batch", "read_config", "edit_config"} <= {
            definition["name"] for definition in request["tools"]
        }
        payload = json.dumps(request)
        for private in (str(home), "not-for-model", "assistant-config-undo.json", "retained"):
            assert private not in payload
    results = dict(last_result(model.calls[i][1]) for i in (1, 3, 5, 7, 9, 11, 13, 15, 16, 18))
    assert results["rejectread"] == {"status": "declined", "changed": False}
    assert results["inspect"]["entries"] == [{"key": "video.distance", "type": "integer", "value": 8}]
    assert results["decline"] == {"status": "declined", "changed": False}
    for key in ("busy", "stale"):
        assert results[key]["status"] == "failed" and not results[key]["changed"]
        assert results[key]["code"] == key
    for key in ("accept", "again", "restore", "forlocal"):
        assert results[key]["status"] == "applied" and results[key]["files"] == 2
        assert results[key]["changes"] == 2
    assert results["again"]["undoRef"] == results["receipt"]["undoRef"]
    assert results["accept"]["undoRef"] != results["again"]["undoRef"]
    assert "path" not in json.dumps(results["receipt"])
    assert results["restore"]["action"] == "undo" and not results["restore"]["canUndo"]


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="zml-config-") as temp, \
            ThreadingHTTPServer(("127.0.0.1", 0), Model) as model:
        model.calls = []
        model.paths = []
        model.script = [
            call("config_values", "rejectread", {"path": JSON_PATH, "key": "other"}),
            text("read declined"),
            call("config_values", "inspect", {"path": JSON_PATH, "key": "video.distance"}),
            text("field checked"),
        ]
        for ident in ("decline", "busy", "stale", "accept", "again"):
            model.script.extend([call("config_batch", ident, {"action": "apply", "changes": CHANGES}),
                                 text(ident + " checked")])
        model.script.extend([call("config_values", "receipt", {}), "restore", text("restored after restart")])
        model.script.extend([call("config_batch", "forlocal", {"action": "apply", "changes": CHANGES}),
                             "drop"])
        thread = threading.Thread(target=model.serve_forever, daemon=True)
        thread.start()
        try:
            run(Path(sys.argv[1]).resolve(), sys.argv[2], Path(temp), model)
        finally:
            model.shutdown()
            thread.join()
