#!/usr/bin/env bash
# Run as a regular user in a source snapshot with zml-source.tar.gz alongside it.
set -euo pipefail
target=$1
version=$2
[[ $version =~ ^(0|[1-9][0-9]{0,8})\.(0|[1-9][0-9]{0,8})\.(0|[1-9][0-9]{0,8})$ ]]
[[ $(uname -m) == x86_64 && $EUID != 0 ]]
case "$target" in
    arch) command -v makepkg >/dev/null ;;
    fedora44) [[ $(rpm --eval '%{?fedora}') == 44 ]] || exit 2 ;;
    el10) [[ $(rpm --eval '%{?rhel}') == 10 ]] || exit 2 ;;
    *) exit 2 ;;
esac
mkdir -p build/dist
work=$(mktemp -d "$PWD/build/$target.XXXXXXXX")
source_file=zml-source-v$version.tar.gz
cp zml-source.tar.gz "$work/$source_file"
case "$target" in
    arch)
        digest=$(sha256sum "$work/$source_file" | cut -d' ' -f1)
        sed -e "s/^pkgver=.*/pkgver=$version/" -e "s/@SOURCE_SHA256@/$digest/" \
            packaging/arch/PKGBUILD > "$work/PKGBUILD"
        (cd "$work" && PKGEXT=.pkg.tar.zst makepkg --noconfirm)
        package="$work/zml-$version-1-x86_64.pkg.tar.zst"
        pacman -Qip "$package"
        ;;
    fedora44|el10)
        dist=.fc44
        if [[ $target == el10 ]]; then dist=.el10; fi
        rpmbuild -bb --define "_topdir $work" --define "_sourcedir $work" \
            --define "zml_version $version" --define "dist $dist" \
            --define "_smp_build_ncpus ${JOBS:-3}" packaging/rpm/zml.spec
        package="$work/RPMS/x86_64/zml-$version-1$dist.x86_64.rpm"
        rpm -qip "$package"
        rpm -qpR "$package" | grep -F 'libqt6keychain.so'
        ;;
esac
cp "$package" build/dist/
