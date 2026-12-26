"""Build the Ubuntu packages and seal the exact files accepted by the release job."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import stat
import subprocess
import tempfile
import zipfile

from source import verify_source

ROOT = Path(__file__).resolve().parents[2]
VERSION = r"(?:0|[1-9][0-9]{0,8})(?:\.(?:0|[1-9][0-9]{0,8})){2}"
PLATFORMS = {"zml-linux-x64": "zml", "zml-windows-x64": "zml.exe"}
LINUX_LIBRARIES = ("libqt6core6t64", "libqt6networkauth6", "libqt6keychain1", "libarchive13t64")


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def check(condition, message):
    if not condition:
        raise ValueError(message)


def ubuntu_package(version, workspace):
    build = Path("build/linux-x64").resolve()
    out = Path("build/dist").resolve()
    out.mkdir(parents=True, exist_ok=True)
    binary = build / "zml"
    check((build / "zml-version.txt").read_bytes() == (version + "\n").encode(), "Wrong Linux version")
    check(not binary.is_symlink() and binary.read_bytes()[:7] == b"\x7fELF\x02\x01\x01", "Expected ELF64")
    dynamic = subprocess.check_output(["readelf", "-d", binary], text=True)
    check("RPATH" not in dynamic and "RUNPATH" not in dynamic, "Unexpected Linux library path")

    # Resolve packages and minimum ABI versions against the distribution used for the build.
    deb = workspace / "debian/zml"
    (deb / "usr/bin").mkdir(parents=True)
    (deb / "DEBIAN").mkdir()
    shutil.copyfile(binary, deb / "usr/bin/zml")
    (deb / "usr/bin/zml").chmod(0o755)
    control = f"""Package: zml
Version: {version}
Architecture: amd64
Maintainer: huy264128-netizen <huy264128-netizen@users.noreply.github.com>
Section: games
Priority: optional
Homepage: https://github.com/huy264128-netizen/zml-launcher
Description: Unofficial launcher for Minecraft Java Edition
"""
    (workspace / "debian/control").write_text("Source: zml\n\n" + control)
    shlibs = subprocess.check_output(["dpkg-shlibdeps", "-O", "debian/zml/usr/bin/zml"],
                                     cwd=workspace, text=True).strip()
    check(shlibs.startswith("shlibs:Depends=") and "libqt6keychain" in shlibs, "Missing runtime dependencies")
    # Qt loads the platform/TLS plugins and QtKeychain can load libsecret at runtime.
    depends = (shlibs.split("=", 1)[1]
               + ", qt6-qpa-plugins, libssl3t64, libsecret-1-0, ca-certificates, fonts-dejavu-core")
    (deb / "DEBIAN/control").write_text(control + f"Depends: {depends}\nRecommends: aria2, qt6-wayland\n")
    docs = deb / "usr/share/doc/zml"
    docs.mkdir(parents=True)
    shutil.copyfile(ROOT / "LICENSE", docs / "copyright")
    shutil.copyfile(ROOT / "include/MaoTL/LICENSE", docs / "MaoTL-LICENSE")
    shutil.copyfile(ROOT / "docs/Privacy.md", docs / "Privacy.md")
    desktop = deb / "usr/share/applications/zml.desktop"
    desktop.parent.mkdir(parents=True)
    shutil.copyfile(ROOT / "packaging/zml.desktop", desktop)
    icon = deb / "usr/share/icons/hicolor/256x256/apps/zml.png"
    icon.parent.mkdir(parents=True)
    shutil.copyfile(ROOT / "assets/zml.png", icon)

    subprocess.run(["dpkg-deb", "--build", "--root-owner-group", deb,
                    out / f"zml_{version}_amd64.deb"], check=True)

    archive = build / "zml-linux-x64.zip"
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED, strict_timestamps=False) as package:
        prefix = "zml-linux-x64/"
        package.write(binary, prefix + "zml")
        package.write(build / "zml-version.txt", prefix + "zml-version.txt")
        package.write(ROOT / "LICENSE", prefix + "LICENSE")
        package.write(docs / "MaoTL-LICENSE", prefix + "licenses/MaoTL-LICENSE")
        package.write(docs / "Privacy.md", prefix + "Privacy.md")
        package.write("zml-source.tar.gz", prefix + "sources/zml-source.tar.gz")
        for name in LINUX_LIBRARIES:
            package.write(f"/usr/share/doc/{name}/copyright", prefix + f"licenses/{name}.txt")
        packages = " ".join(dep.split()[0] for dep in depends.split(","))
        package.writestr(prefix + "INSTALL.txt", "Ubuntu 26.04 LTS amd64\n"
                         f"sudo apt install {packages}\n"
                         "Extract into a user-owned directory and run ./zml\n"
                         "For a managed installation use the .deb and update with apt.\n")
    shutil.copyfile(archive, out / archive.name)


def check_inventory(archive, platform):
    prefix = platform + "/"
    files = {name.removeprefix(prefix) for name in archive.namelist()}
    expected = {PLATFORMS[platform], "zml-version.txt", "LICENSE", "Privacy.md", "sources/zml-source.tar.gz"}
    if platform == "zml-linux-x64":
        expected.update({"INSTALL.txt", "licenses/MaoTL-LICENSE"})
        expected.update(f"licenses/{name}.txt" for name in LINUX_LIBRARIES)
    else:
        expected.update({"build-info.json", "windows-dependencies.json", "THIRD-PARTY-NOTICES.txt",
                         "licenses/MaoTL/LICENSE", "licenses/gcc-runtime/copyright", "licenses/mingw-w64/copyright"})
        manifest = (ROOT / "cmake/windows-dependencies.json").read_bytes()
        check(archive.read(prefix + "windows-dependencies.json") == manifest, "Windows SDK manifest mismatch")
        sdk = json.loads(manifest)
        for group, folder in (("archives", "sources/"), ("jni", "sources/openjdk-jni/")):
            for entry in sdk[group]:
                name = folder + entry["file"]
                expected.add(name)
                with archive.open(prefix + name) as stream:
                    check(hashlib.file_digest(stream, "sha256").hexdigest() == entry["sha256"],
                          f"Unexpected Windows dependency: {name}")
                if group == "archives":
                    base = "licenses/" + entry["directory"] + "/"
                    notices = {n for n in files if n.startswith(base) and re.fullmatch(
                        r"(COPYING|LICENSE|LICENSES/[\w.+-]+\.txt)", n.removeprefix(base))}
                    check(notices, f"Missing notices for {entry['file']}")
                    expected.update(notices)
    check(files == expected, f"Unexpected {platform} contents: {sorted(files ^ expected)}")


def inspect_zip(path, version, source_hash):
    prefix = path.stem + "/"
    check(0 < path.stat().st_size <= 256 * 1024**2, "Invalid update archive size")
    with zipfile.ZipFile(path) as archive:
        names = archive.namelist()
        check(len(names) == len(set(map(str.casefold, names))) <= 16384, "Duplicate or excessive ZIP entries")
        for info in archive.infolist():
            name = info.filename
            check(name.startswith(prefix) and "\\" not in name and ":" not in name
                  and not {"", ".", ".."}.intersection(name.split("/"))
                  and stat.S_IFMT(info.external_attr >> 16) in (0, stat.S_IFREG) and not info.flag_bits & 1,
                  f"Unsafe ZIP entry {name}")
        check_inventory(archive, path.stem)
        program = archive.getinfo(prefix + PLATFORMS[path.stem])
        check(0 < program.file_size <= 128 * 1024**2, "Invalid executable size")
        if path.stem == "zml-linux-x64":
            check(program.external_attr >> 16 & 0o111, "Linux executable bit missing")
        check(archive.read(prefix + "zml-version.txt") == (version + "\n").encode(), "Wrong version marker")
        check(archive.read(prefix + "LICENSE") == (ROOT / "LICENSE").read_bytes(), "Wrong license")
        check(hashlib.sha256(archive.read(prefix + "sources/zml-source.tar.gz")).hexdigest()
              == source_hash, "Mismatched source snapshot")
        check(archive.testzip() is None, "Corrupt ZIP")


def seal(directory, version, commit, verify=False):
    check(re.fullmatch(VERSION, version) and re.fullmatch(r"[0-9a-f]{40}", commit), "Invalid release identity")
    source = f"zml-source-v{version}.tar.gz"
    targets = {
        "zml-linux-x64.zip": "Ubuntu 26.04 LTS amd64",
        "zml-windows-x64.zip": "Windows x64",
        f"zml_{version}_amd64.deb": "Ubuntu 26.04 LTS amd64",
        f"zml-{version}-1-x86_64.pkg.tar.zst": "Arch Linux x86_64",
        f"zml-{version}-1.fc44.x86_64.rpm": "Fedora 44 x86_64",
        f"zml-{version}-1.el10.x86_64.rpm": "Rocky Linux 10 x86_64 (EPEL 10)",
    }
    assets = ["LICENSE", source, *targets]
    expected = set(assets)
    if verify:
        expected.update(("manifest.json", "SHA256SUMS"))
    check({p.name for p in directory.iterdir()} == expected, "Missing or unexpected release files")
    for path in directory.iterdir():
        check(path.is_file() and not path.is_symlink() and path.stat().st_size, f"Invalid asset {path.name}")
    check((directory / "LICENSE").read_bytes() == (ROOT / "LICENSE").read_bytes(), "Wrong project license")
    verify_source(directory / source, tracked=True)
    source_hash = sha256(directory / source)
    for platform in PLATFORMS:
        inspect_zip(directory / (platform + ".zip"), version, source_hash)
    manifest = {
        "version": version, "tag": f"v{version}" if version != "0.0.0" else None, "commit": commit,
        "targets": targets,
        "assets": {name: {"size": (directory / name).stat().st_size, "sha256": sha256(directory / name)}
                   for name in sorted(assets)},
    }
    def emit(name, content):
        file = directory / name
        if verify:
            check(file.read_bytes() == content.encode(), f"Invalid {name}")
        else:
            file.write_bytes(content.encode())
    emit("manifest.json", json.dumps(manifest, sort_keys=True, indent=2) + "\n")
    emit("SHA256SUMS", "".join(f"{sha256(directory / name)}  {name}\n"
                              for name in sorted([*assets, "manifest.json"])))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("linux", "seal", "verify"))
    parser.add_argument("version")
    parser.add_argument("--commit")
    parser.add_argument("--directory", type=Path, default=Path("release"))
    args = parser.parse_args()
    check(re.fullmatch(VERSION, args.version), "Invalid version")
    if args.action == "linux":
        with tempfile.TemporaryDirectory() as temp:
            ubuntu_package(args.version, Path(temp))
    else:
        seal(args.directory, args.version, args.commit, args.action == "verify")
