"""Use an isolated Linux XDG profile, dummy credentials and loopback-only HTTP."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def run(binary, language, home):
    config = home / "config" / "ZML Launcher"
    config.mkdir(parents=True)
    game = home / "game"
    instance = game / "instances" / "Solo"
    (instance / "zml").mkdir(parents=True)
    (home / ".download-fixture").touch()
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
    (game / "zml").mkdir()
    library = game / ".modlib"
    library.mkdir()
    digest = hashlib.sha256(b"synthetic").hexdigest()
    unused = library / f"modrinth--{digest}--PRIVATE_unused.jar"
    used = library / f"modrinth--{digest}--PRIVATE_used.jar"
    unused.write_bytes(b"synthetic-library")
    used.write_bytes(b"synthetic-link")
    other = game / "instances" / "Sibling"
    (other / "zml").mkdir(parents=True)
    (other / "zml" / "config.json").write_text('{"minecraftVersion":"1.20"}')
    (other / "mods").mkdir()
    linked = other / "mods" / "PRIVATE_link.jar"
    linked.hardlink_to(used)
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
    subprocess.run([binary], cwd=home, env=env, check=True, timeout=80)
    assert unused.read_bytes() == b"synthetic-library"
    assert used.read_bytes() == b"synthetic-link" and used.samefile(linked)
    assert (home / "tmp" / "PRIVATE_target.zip").read_bytes() == b"test file\n"
    assert (home / "tmp" / "PRIVATE_slow.bin").read_bytes() == b"x" * (1536 * 1024)
    saved = config / "assistant-sessions.json"
    if saved.exists() and "PRIVATE_" in saved.read_text():
        raise AssertionError("Private fixture data was persisted in chat history")


if __name__ == "__main__":
    if not shutil.which("aria2c", path="/usr/bin:/bin"):
        sys.exit(77)
    with tempfile.TemporaryDirectory(prefix="zml-download-entry-") as temp:
        run(Path(sys.argv[1]).resolve(), sys.argv[2], Path(temp))
