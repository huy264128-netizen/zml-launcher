"""Exercise built-ins, import and recovery in a disposable, offline profile."""

import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def run(binary: Path, language: str, scale: str, home: Path):
    config = home / "config" / "ZML Launcher"
    config.mkdir(parents=True)
    game = home / "game"
    game.mkdir()
    # Populate the actual instance view. No executable, account or game data.
    for name in ["Adventure", "Creative", "Forge Test", "Local", "Server", "Survival"]:
        settings = game / "instances" / name / "zml"
        settings.mkdir(parents=True)
        (settings / "config.json").write_text('{"minecraftVersion":"1.20.4"}')
    (home / "runtime").mkdir(mode=0o700)
    (home / "tmp").mkdir()
    (home / ".theme-entry-test").touch()
    launcher = config / "launcher.json"
    launcher.write_text(json.dumps({
        "initialized": True, "language": language, "defaultDirectory": str(game),
        "scanJavaOnStartup": False, "autoInstallJava": False,
        "checkLauncherUpdates": False, "autoUpdateJava": False,
    }))
    (config / "mirrorPolicy.json").write_text('{"autoRankOnStartup":false}')
    (config / "dotMinecraft.json").write_text(json.dumps([{"path": str(game)}]))
    screen = home / "screen.json"
    screen.write_text(json.dumps({"screens": [{
        "name": "ZML", "width": 2560, "height": 1800, "logicalDpi": 96,
        "logicalBaseDpi": 96, "devicePixelRatio": 1,
    }]}))
    env = {
        "PATH": "/usr/bin:/bin", "LANG": "C.UTF-8", "HOME": str(home),
        "XDG_CONFIG_HOME": str(home / "config"), "XDG_DATA_HOME": str(home / "data"),
        "XDG_CACHE_HOME": str(home / "cache"), "XDG_STATE_HOME": str(home / "state"),
        "XDG_RUNTIME_DIR": str(home / "runtime"), "TMPDIR": str(home / "tmp"),
        "DBUS_SESSION_BUS_ADDRESS": f"unix:path={home}/no-session",
        "DBUS_SYSTEM_BUS_ADDRESS": f"unix:path={home}/no-system",
        "QT_QPA_PLATFORM": f"offscreen:configfile={screen}", "QT_STYLE_OVERRIDE": "Fusion",
        "QT_IM_MODULE": "compose", "QT_IM_MODULES": "compose", "QT_SCALE_FACTOR": scale,
        "ZML_THEME_TEST_HOME": str(home), "ZML_THEME_TEST_UI": language,
    }
    if os.environ.get("ZML_VISUAL_REPORT"):
        env["ZML_VISUAL_REPORT"] = os.environ["ZML_VISUAL_REPORT"]
    screenshots = os.environ.get("ZML_THEME_SCREENSHOTS")
    if screenshots:
        target = Path(screenshots).resolve() / f"{language}-{scale}"
        target.mkdir(parents=True, exist_ok=True)
        env["ZML_THEME_SCREENSHOTS"] = str(target)

    ids = [
        "zml.cloud-white", "zml.apricot-paper", "zml.material-mint",
        "zml.midnight-oled", "zml.arctic-frost", "zml.neon-cyber",
        "zml.meadow-blocks", "zml.amber-terminal", "zml.sakura-notes", "zml.native",
    ]

    def check(phase, expected, **flags):
        command = [binary]
        if phase == "rescue":
            command.append("--no-theme")
        subprocess.run(command, cwd=home, check=True, timeout=20,
                       env={**env, "ZML_THEME_PHASE": phase, **flags})
        result = json.loads(launcher.read_text())
        if result.get("theme") != expected or result["language"] != language:
            raise AssertionError(f"Unexpected settings after {phase}")

    if sys.argv[4:] == ["--appearance"]:
        for phase, effect in [("glass-off", "off"), ("glass-liquid", "liquid"), ("glass-on", "frosted")]:
            check(phase, "")
            settings = json.loads(launcher.read_text())
            if settings.get("visualEffect") != effect or settings.get("frostedGlass") != (effect != "off"):
                raise AssertionError(f"Unexpected visual effect after {phase}")
        image = home / "custom.png"
        if settings.get("wallpaper") != str(image) or settings.get("wallpaperTransparency") != 40:
            raise AssertionError("Custom wallpaper settings were not saved")
        check("wallpaper-loaded", "")
        image.unlink()
        check("wallpaper-missing", "")
        if json.loads(launcher.read_text()).get("wallpaper") != str(image):
            raise AssertionError("Missing image fallback overwrote the saved choice")
        return

    for palette in ["light", "dark"]:
        check("sequence", "", ZML_THEME_PALETTE=palette)
        previous = ""
        for expected in ["default:dark", "default:light", "",
                         *(f"builtin:{theme_id}" for theme_id in ids), ""]:
            check("builtin", expected, ZML_THEME_PREVIOUS=previous,
                  ZML_THEME_NEXT=expected, ZML_THEME_PALETTE=palette)
            if (config / "themes").exists():
                raise AssertionError("Bundled themes must not be copied into the profile")
            previous = expected
    for phase in ["apply", "reopen", "rescue", "default"]:
        check(phase, "package:zml.fixture" if phase in {"apply", "reopen"} else "")
    check("complete", "package:studio.complete")
    check("complete-reopened", "")
    check("legacy", "")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="zml-theme-") as tmp:
        run(Path(sys.argv[1]).resolve(), sys.argv[2], sys.argv[3], Path(tmp))
