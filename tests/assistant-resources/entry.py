"""Launch main() with an isolated profile, a local ZIP and two synthetic saves."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from zipfile import ZipFile


def run(binary, language, home):
    config = home / "config" / "ZML Launcher"
    config.mkdir(parents=True)
    game = home / "game"
    instance = game / "instances" / "Solo"
    incoming = instance / "zml" / "assistant-imports"
    incoming.mkdir(parents=True)
    (home / ".resource-test").touch()
    (home / "runtime").mkdir(mode=0o700)
    (home / "tmp").mkdir()
    (config / "launcher.json").write_text(json.dumps({
        "initialized": True, "language": language, "scanJavaOnStartup": False,
        "checkLauncherUpdates": False, "autoInstallJava": False, "autoUpdateJava": False,
    }))
    # Keep the production startup ranker from measuring external hosts in this fixture.
    (config / "mirrorPolicy.json").write_text('{"autoRankOnStartup":false}')
    (config / "dotMinecraft.json").write_text(json.dumps([{"path": str(game)}]))
    (instance / "zml" / "config.json").write_text('{"minecraftVersion":"1.21"}')
    for name in ("Selected", "Other"):
        folder = instance / "saves" / name
        folder.mkdir(parents=True)
        (folder / "level.dat").write_bytes(b"synthetic-world-data")
    with ZipFile(incoming / "Palette.zip", "w") as fixture:
        fixture.writestr("pack.mcmeta", '{"pack":{"pack_format":34}}')
        fixture.writestr("assets/example/text.txt", "synthetic-local-content")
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
    }
    if "ZML_INTEGRATION_SCREENSHOTS" in os.environ:
        env["ZML_INTEGRATION_SCREENSHOTS"] = os.environ["ZML_INTEGRATION_SCREENSHOTS"]
    subprocess.run([binary], cwd=home, env=env, check=True, timeout=60)
    assert (instance / "resourcepacks" / "Palette.zip").read_bytes() == (incoming / "Palette.zip").read_bytes()
    for name in ("Selected", "Other"):
        assert (instance / "saves" / name / "level.dat").read_bytes() == b"synthetic-world-data"
    saved = config / "assistant-sessions.json"
    if saved.exists():
        text = saved.read_text()
        for word in ("Palette.zip", "synthetic-local-content", "synthetic-world-data", "archiveRef", "worldRef"):
            if word in text:
                raise AssertionError("Private resource details persisted in chat history")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="zml-resources-entry-") as temp:
        run(Path(sys.argv[1]).resolve(), sys.argv[2], Path(temp))
