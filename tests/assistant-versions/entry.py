"""Test ZML's Linux main() with only local fixtures and a loopback model."""

import hashlib
import json
import platform
import subprocess
import sys
import tempfile
from pathlib import Path


def save_json(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value), encoding="utf-8")


def load_json(path):
    return json.loads(path.read_text(encoding="utf-8"))


def run(binary, language, home):
    profile = home / "config" / "ZML Launcher"
    game = home / "game"
    selected = game / "instances" / "Solo"
    other = game / "instances" / "Other"
    (home / ".version-fixture").touch()
    (home / "runtime").mkdir(mode=0o700)
    (home / "tmp").mkdir()
    save_json(profile / "launcher.json", {
        "initialized": True, "language": language, "scanJavaOnStartup": False,
        "checkLauncherUpdates": False, "autoInstallJava": False, "autoUpdateJava": False,
    })
    # Keep the production startup ranker from measuring external hosts in this fixture.
    save_json(profile / "mirrorPolicy.json", {"autoRankOnStartup": False})
    save_json(profile / "dotMinecraft.json", [{"path": str(game)}])
    save_json(game / "zml/instanceSelection.json", {"selectedInstance": "Solo"})
    runtimes = []
    for major in (17, 21):
        java = home / f"PRIVATE_RUNTIME_{major}"
        executable = java / "bin/java"
        executable.parent.mkdir(parents=True)
        executable.write_bytes(b"inert fixture, never executed")
        executable.chmod(0o700)
        (java / "release").write_text(
            f'JAVA_VERSION="{major}.0.5"\nOS_ARCH="{platform.machine()}"\n'
            'IMPLEMENTOR="PRIVATE_VENDOR"\n', encoding="utf-8")
        runtimes.append({"name": "PRIVATE_VENDOR", "version": f"{major}.0.5", "path": str(java)})
    save_json(profile / "java.json", runtimes)
    for name, major in (("1.20.4", 17), ("1.21.1", 21)):
        directory = "[Managed]" + name
        folder = game / "versions" / directory
        data = b"test client, never executed"
        save_json(folder / "zml/version.json", {"managed": True, "minecraftVersion": name})
        save_json(folder / (directory + ".json"), {
            "id": name, "type": "release", "mainClass": "fixture.Inert",
            "javaVersion": {"majorVersion": major},
            "downloads": {"client": {"size": len(data), "sha1": hashlib.sha1(data).hexdigest()}},
        })
        (folder / (directory + ".jar")).write_bytes(data)
    for instance in (selected, other):
        save_json(instance / "zml/config.json", {"minecraftVersion": "1.20.4"})
        save_json(instance / "zml/jvmArgs.json", [
            {"arguments": ["-Xmx2048M"]}, {"arguments": ["-Dflag=PRIVATE_JVM_VALUE"]}])
    previous = (other / "zml/config.json").read_bytes()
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
    subprocess.run([binary], cwd=home, env=env, check=True, timeout=65)
    config = load_json(selected / "zml/config.json")
    assert config["selectedJvm"] == runtimes[1]["path"]
    assert config["minecraftVersion"] == "1.21.1"
    heap = load_json(selected / "zml/jvmArgs.json")
    assert {"arguments": ["-Xmx4096M"]} in heap
    assert {"arguments": ["-XX:+UseG1GC"]} in heap
    assert {"arguments": ["-Dflag=PRIVATE_JVM_VALUE"]} in heap
    assert (other / "zml/config.json").read_bytes() == previous
    assert {"arguments": ["-Xmx2048M"]} in load_json(other / "zml/jvmArgs.json")
    assert not (profile / "runtimes").exists()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="zml-version-entry-") as temp:
        run(Path(sys.argv[1]).resolve(), sys.argv[2], Path(temp))
