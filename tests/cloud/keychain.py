"""Run QtKeychain tests only inside a temporary HOME with a private D-Bus."""
import os
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory(prefix="zml-keychain-") as tmp:
    env = dict(HOME=tmp, XDG_RUNTIME_DIR=tmp, XDG_CURRENT_DESKTOP="GNOME",
               XDG_DATA_HOME=tmp, XDG_CONFIG_HOME=tmp, PATH=os.environ["PATH"],
               ZML_TEST_KEYCHAIN="isolated")
    subprocess.run(["dbus-run-session", "--", "sh", "-ec", """
        printf test-only | gnome-keyring-daemon --unlock --components=secrets --control-directory="$HOME"
        exec "$1" roundTrip
    """, "sh", sys.argv[1]], env=env, check=True)
    env.update(ZML_TEST_KEYCHAIN="unavailable", DBUS_SESSION_BUS_ADDRESS="unix:path=" + tmp + "/missing")
    subprocess.run([sys.argv[1], "unavailable"], env=env, check=True)
