#!/usr/bin/env bash
# Run only inside the disposable Ubuntu 26.04 amd64 job container.
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive
[[ $(dpkg --print-architecture) == amd64 ]]
grep -Fx 'VERSION_ID="26.04"' /etc/os-release
case "$1" in
    linux)
        packages=(gcc-15 g++-15 qt6-base-dev qt6-networkauth-dev qt6-tools-dev qtkeychain-qt6-dev
                  libarchive-dev dpkg-dev aria2 dbus-daemon dbus-x11 gnome-keyring libsecret-1-0
                  openssl fonts-dejavu-core qt6-qpa-plugins qt6-base-private-dev qt6-shader-baker
                  xvfb xauth libgl1-mesa-dri libglx-mesa0)
        if [[ ${TEST_GROUP:-all} == all || $TEST_GROUP == player-services ]]; then
            packages+=(cargo rustc libssl-dev libseccomp-dev)
        fi
        # Test real Chinese glyphs and the Qt file dialog translation in UI test jobs.
        if [[ ${TEST_GROUP:-all} != player-services ]]; then
            packages+=(fonts-noto-cjk qt6-translations-l10n)
        fi ;;
    windows)
        packages=(g++-mingw-w64-x86-64-posix binutils-mingw-w64-x86-64
                  libarchive-tools libglib2.0-0t64 curl) ;;
    *) exit 2 ;;
esac
apt-get -o Acquire::Retries=3 update
apt-get -o Acquire::Retries=3 install -y --no-install-recommends \
    ca-certificates cmake ninja-build openjdk-17-jdk-headless python3 pkg-config qt6-l10n-tools \
    ccache zstd xz-utils "${packages[@]}"
# Test file permissions and a disposable Secret Service as a real, unprivileged user.
useradd --create-home --shell /bin/bash zmlci
