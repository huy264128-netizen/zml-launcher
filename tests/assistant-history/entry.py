"""Run the real Linux main() with an isolated profile and only synthetic data."""
import json
import subprocess
import sys
import tempfile
from pathlib import Path


def write(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(value, encoding="utf-8")


def save(path, value):
    write(path, json.dumps(value))


def run(binary, language, scenario, home):
    profile = home / "config" / "ZML Launcher"
    game = home / "game"
    storage = home / "PRIVATE_STORAGE_LOCATION"
    storage.mkdir()
    (home / ".history-fixture").touch()
    (home / "runtime").mkdir(mode=0o700)
    (home / "tmp").mkdir()
    save(profile / "launcher.json", {
        "initialized": True, "language": language, "scanJavaOnStartup": False,
        "checkLauncherUpdates": False, "autoInstallJava": False, "autoUpdateJava": False,
    })
    # Keep the production startup ranker from measuring external hosts in this fixture.
    save(profile / "mirrorPolicy.json", {"autoRankOnStartup": False})
    save(profile / "dotMinecraft.json", [{"path": str(game)}])
    save(profile / "storageAccounts.json", [{
        "name": "PRIVATE_ACCOUNT", "provider": "local", "isDefault": True,
        "uuid": "827788cb-272a-44a7-b89c-db5c77cfb110", "rootDirectory": str(storage),
    }])
    save(game / "zml/instanceSelection.json", {"selectedInstance": "Solo"})
    for name in ("Solo", "Other"):
        folder = game / "instances" / name
        save(folder / "zml/config.json", {"minecraftVersion": "1.20.4", "fabricVersion": "0.16.0"})
        save(folder / "zml/jvmArgs.json", [{"arguments": ["-Darg=PRIVATE_ARGUMENT"]}])
        save(folder / "config/example.json", {"setting": "PRIVATE_SETTING"})
        write(folder / "saves/Aster/level.dat", f"PRIVATE_{name}_A")
        write(folder / "saves/Pine/level.dat", f"PRIVATE_{name}_B")
        write(folder / "screenshots/example.png", "PRIVATE_SCREEN")
    env = {
        "PATH": "/usr/bin:/bin", "LANG": "C.UTF-8", "HOME": str(home),
        "TMPDIR": str(home / "tmp"), "XDG_CONFIG_HOME": str(home / "config"),
        "XDG_CACHE_HOME": str(home / "cache"), "XDG_DATA_HOME": str(home / "data"),
        "XDG_STATE_HOME": str(home / "state"), "XDG_RUNTIME_DIR": str(home / "runtime"),
        "DBUS_SESSION_BUS_ADDRESS": f"unix:path={home}/no-session-bus",
        "DBUS_SYSTEM_BUS_ADDRESS": f"unix:path={home}/no-system-bus",
        "QT_QPA_PLATFORM": "offscreen", "QT_STYLE_OVERRIDE": "Fusion",
        "QT_IM_MODULE": "compose", "QT_IM_MODULES": "compose", "NO_PROXY": "127.0.0.1",
        "ZML_TEST_LANG": language, "ZML_TEST_HOME": str(home), "ZML_HISTORY_SCENARIO": scenario,
    }
    subprocess.run([binary], cwd=home, env=env, check=True, timeout=80)
    if scenario == "launcher":
        selected = game / "instances/Solo"
        other = game / "instances/Other"
        assert (selected / "saves/Aster/level.dat").read_text() == "PRIVATE_Solo_A"
        assert (selected / "saves/Pine/level.dat").read_text() == "PRIVATE_PINE_CHANGED"
        assert (other / "saves/Aster/level.dat").read_text() == "PRIVATE_Other_A"
        assert (other / "saves/Pine/level.dat").read_text() == "PRIVATE_Other_B"
        assert any(storage.rglob("r-*.json"))
        assert not (other / "zml/cloud-sync.json").exists()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="zml-assistant-history-") as directory:
        run(Path(sys.argv[1]).resolve(), sys.argv[2], sys.argv[3], Path(directory))
