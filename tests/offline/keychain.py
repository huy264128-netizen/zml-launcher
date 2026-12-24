"""Run the mock Microsoft account flow with a private Secret Service on Linux."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


with tempfile.TemporaryDirectory(prefix="zml-account-") as home:
    Path(home, "zml-test-home").touch()
    env = dict(HOME=home, XDG_DATA_HOME=home, XDG_CONFIG_HOME=home, LANG="C.UTF-8",
               XDG_RUNTIME_DIR=home, XDG_CURRENT_DESKTOP="GNOME",
               QT_QPA_PLATFORM="offscreen", QT_STYLE_OVERRIDE="Fusion",
               PATH=os.environ["PATH"], ZML_ACCOUNT_KEYCHAIN="isolated")
    subprocess.run(["dbus-run-session", "--", "sh", "-ec", """
        printf test-only | gnome-keyring-daemon --unlock --components=secrets --control-directory="$HOME"
        exec "$1" accountKeychain
    """, "sh", sys.argv[1]], env=env, check=True)
    env.update(ZML_ACCOUNT_KEYCHAIN="unavailable",
               DBUS_SESSION_BUS_ADDRESS="unix:path=" + home + "/missing")
    subprocess.run([sys.argv[1], "accountKeychain"], env=env, check=True)
