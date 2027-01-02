#!/usr/bin/env bash
# Only run inside disposable CI containers. /input is the shared source tarball.
set -euo pipefail
action=$1
target=$2
version=$3
[[ $action == build || $action == smoke ]]
[[ $(uname -m) == x86_64 ]]
case "$target" in
    arch)
        pacman -Syu --noconfirm --needed archlinux-keyring
        if [[ $action == build ]]; then
            pacman -S --needed --noconfirm base-devel cmake ninja jdk17-openjdk libglvnd \
                qt6-base qt6-tools qt6-networkauth qtkeychain-qt6 libarchive libsecret \
                openssl ca-certificates ttf-dejavu rust python libseccomp qt6-shadertools bubblewrap xdg-dbus-proxy
        else
            # Container images may skip documentation. Test the complete installed package.
            sed '/^[[:space:]]*NoExtract[[:space:]]*=/d' /etc/pacman.conf >/tmp/zml-pacman.conf
            pacman --config /tmp/zml-pacman.conf -U --noconfirm "/dist/zml-$version-1-x86_64.pkg.tar.zst"
            pacman -Q zml
            [[ $(pacman -Q zml) == "zml $version-1" ]]
        fi
        ;;
    fedora44|el10)
        if [[ $target == el10 ]]; then
            dist=el10
            jdk=java-21-openjdk-devel
            dnf -y install dnf-plugins-core epel-release
            dnf config-manager --set-enabled crb
        else
            dist=fc44
            jdk=java-25-openjdk-devel
        fi
        dnf -y install shadow-utils util-linux
        if [[ $action == build ]]; then
            dnf -y install rpm-build redhat-rpm-config gcc-c++ cmake ninja-build "$jdk" \
                qt6-qtbase-devel qt6-qtnetworkauth-devel qt6-qttools-devel qt6-linguist \
                qtkeychain-qt6-devel libarchive-devel tar gzip cargo rust python3 pkgconf-pkg-config \
                openssl-devel libseccomp-devel
        else
            dnf -y --setopt=install_weak_deps=False --setopt=tsflags= install "/dist/zml-$version-1.$dist.x86_64.rpm"
            rpm -q zml
            [[ $(rpm -q zml) == "zml-$version-1.$dist.x86_64" ]]
        fi
        ;;
    *) exit 2 ;;
esac
useradd --create-home --shell /bin/bash zmlci
cd /home/zmlci
if [[ $action == build ]]; then
    runuser -u zmlci -- cp /input zml-source.tar.gz
    runuser -u zmlci -- tar -xzf zml-source.tar.gz --strip-components=1
    if [[ -f /google-client.json ]]; then
        export ZML_GOOGLE_OAUTH_JSON=/home/zmlci/google-client.json
        install -m 600 -o zmlci /google-client.json "$ZML_GOOGLE_OAUTH_JSON"
    fi
    runuser -u zmlci -- bash scripts/ci/native.sh "$target" "$version"
    cp build/dist/* /dist/
else
    set -x
    test -x /usr/bin/zml
    test -s /usr/bin/SandboxAgent.jar
    for notice in LICENSE-MIT LICENSE-APACHE ASM-LICENSE Gson-LICENSE; do
        test -s "/usr/share/zml/modrinth-sandbox/$notice"
    done
    test -s /usr/share/applications/zml.desktop
    test -s /usr/share/icons/hicolor/256x256/apps/zml.png
    test -s /usr/share/zml/LICENSE
    test -s /usr/share/zml/MaoTL-LICENSE
    test -s /usr/share/doc/zml/Privacy.md
    # A minimal runtime must load the packaged Qt plugins without the SDK.
    status=0
    runuser -u zmlci -- env QT_QPA_PLATFORM=offscreen timeout -k 10s 5s /usr/bin/zml || status=$?
    if [[ $status != 124 ]]; then
        echo "Expected the launcher to stay open for five seconds, got status $status" >&2
        exit 1
    fi
    echo "Installed $target $version and verified startup"
fi
