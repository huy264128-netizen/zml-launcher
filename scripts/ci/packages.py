"""Build the Ubuntu packages and seal the exact files accepted by the release job."""
import argparse
import hashlib
import json
import os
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
SANDBOX_NOTICES = ("LICENSE-MIT", "LICENSE-APACHE", "ASM-LICENSE", "Gson-LICENSE")
LINUX_LIBRARIES = ("libqt6core6t64", "libqt6networkauth6", "libqt6keychain1", "libarchive13t64")


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def check(condition, message):
    if not condition:
        raise ValueError(message)


def source_reference(commit, source_hash):
    check(re.fullmatch(r"[0-9a-f]{40}", commit) and re.fullmatch(r"[0-9a-f]{64}", source_hash),
          "Invalid source identity")
    return (
        "Corresponding source (GPLv3) is available independently of the binary download.\n"
        f"ZML exact Git commit and build scripts: https://github.com/huy264128-netizen/zml-launcher/tree/{commit}\n"
        f"GitHub source archive: https://github.com/huy264128-netizen/zml-launcher/archive/{commit}.tar.gz\n"
        f"CI source snapshot SHA-256 (the filtered internal archive, not the GitHub archive): {source_hash}\n"
        f"Exact upstream Windows dependency sources, URLs and SHA-256: "
        f"https://github.com/huy264128-netizen/zml-launcher/blob/{commit}/cmake/windows-dependencies.json\n"
        "The public repository includes MaoTL and the scripts to build this release. "
        "For the Windows static dependencies use the pinned archives listed in windows-dependencies.json. "
        "The distributor must keep equivalent corresponding-source access available.\n"
    ).encode("utf-8")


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
    # Stage the same agent and license files as the native CMake packages.
    subprocess.run(["cmake", "--install", build, "--prefix", "/usr"],
                   env={**os.environ, "DESTDIR": str(deb.resolve())}, check=True)
    notices = deb / "usr/share/zml/modrinth-sandbox"
    agent = deb / "usr/bin/SandboxAgent.jar"
    check(agent.read_bytes() == (build / "SandboxAgent.jar").read_bytes() and agent.stat().st_size,
          "Missing or mismatched sandbox agent")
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
               + ", qt6-qpa-plugins, libssl3t64, libsecret-1-0, ca-certificates, fonts-dejavu-core, bubblewrap, xdg-dbus-proxy")
    (deb / "DEBIAN/control").write_text(control + f"Depends: {depends}\nRecommends: aria2, qt6-wayland\n")
    docs = deb / "usr/share/doc/zml"
    docs.mkdir(parents=True)
    shutil.copyfile(ROOT / "LICENSE", docs / "copyright")
    shutil.copyfile(ROOT / "include/MaoTL/LICENSE", docs / "MaoTL-LICENSE")
    shutil.copyfile(ROOT / "docs/Privacy.md", docs / "Privacy.md")
    desktop = deb / "usr/share/applications/zml.desktop"
    desktop.parent.mkdir(parents=True)
    shutil.copyfile(ROOT / "packaging/zml.desktop", desktop)

    subprocess.run(["dpkg-deb", "--build", "--root-owner-group", deb,
                    out / f"zml_{version}_amd64.deb"], check=True)

    archive = build / "zml-linux-x64.zip"
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED, strict_timestamps=False) as package:
        prefix = "zml-linux-x64/"
        package.write(binary, prefix + "zml")
        package.write(agent, prefix + "SandboxAgent.jar")
        for name in SANDBOX_NOTICES:
            package.write(notices / name, prefix + "licenses/modrinth-sandbox/" + name)
        package.write(build / "zml-version.txt", prefix + "zml-version.txt")
        package.write(ROOT / "LICENSE", prefix + "LICENSE")
        package.write(docs / "MaoTL-LICENSE", prefix + "licenses/MaoTL-LICENSE")
        package.write(docs / "Privacy.md", prefix + "Privacy.md")
        source_commit = os.environ.get("ZML_SOURCE_COMMIT")
        if source_commit:
            snapshot = Path("zml-source.tar.gz")
            verify_source(snapshot)
            package.writestr(prefix + "SOURCE.txt", source_reference(source_commit, sha256(snapshot)))
        else:
            # Preserve the source-inclusive local/development build when no public
            # immutable commit is provided. CI always supplies ZML_SOURCE_COMMIT.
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
    expected = {PLATFORMS[platform], "zml-version.txt", "LICENSE", "Privacy.md", "SOURCE.txt"}
    if platform == "zml-linux-x64":
        expected.update({"INSTALL.txt", "licenses/MaoTL-LICENSE", "SandboxAgent.jar"})
        expected.update("licenses/modrinth-sandbox/" + name for name in SANDBOX_NOTICES)
        expected.update(f"licenses/{name}.txt" for name in LINUX_LIBRARIES)
    else:
        expected.update({"build-info.json", "windows-dependencies.json", "THIRD-PARTY-NOTICES.txt",
                         "licenses/MaoTL/LICENSE", "licenses/gcc-runtime/copyright", "licenses/mingw-w64/copyright"})
        manifest = (ROOT / "cmake/windows-dependencies.json").read_bytes()
        check(archive.read(prefix + "windows-dependencies.json") == manifest, "Windows SDK manifest mismatch")
        sdk = json.loads(manifest)
        for entry in sdk["archives"]:
            base = "licenses/" + entry["directory"] + "/"
            notices = {n for n in files if n.startswith(base) and re.fullmatch(
                r"(COPYING|LICENSE|LICENSES/[\w.+-]+\.txt)", n.removeprefix(base))}
            check(notices, f"Missing notices for {entry['file']}")
            expected.update(notices)
        for entry in sdk["jni"]:
            if entry["file"].startswith("include/"):
                continue
            name = "licenses/openjdk-jni/" + entry["file"]
            expected.add(name)
            check(hashlib.sha256(archive.read(prefix + name)).hexdigest() == entry["sha256"],
                  f"Unexpected JNI notice: {name}")
    check(files == expected, f"Unexpected {platform} contents: {sorted(files ^ expected)}")


def inspect_zip(path, version, commit, source_hash):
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
        check(archive.read(prefix + "SOURCE.txt") == source_reference(commit, source_hash),
              "Mismatched corresponding source reference")
        check(archive.testzip() is None, "Corrupt ZIP")


def seal(directory, version, commit, verify=False, *, source_archive):
    check(re.fullmatch(VERSION, version) and re.fullmatch(r"[0-9a-f]{40}", commit), "Invalid release identity")
    targets = {
        "zml-linux-x64.zip": "Ubuntu 26.04 LTS amd64",
        "zml-windows-x64.zip": "Windows x64",
        f"zml_{version}_amd64.deb": "Ubuntu 26.04 LTS amd64",
        f"zml-{version}-1-x86_64.pkg.tar.zst": "Arch Linux x86_64",
        f"zml-{version}-1.fc44.x86_64.rpm": "Fedora 44 x86_64",
        f"zml-{version}-1.el10.x86_64.rpm": "Rocky Linux 10 x86_64 (EPEL 10)",
    }
    assets = ["LICENSE", *targets]
    expected = set(assets)
    if verify:
        expected.update(("manifest.json", "SHA256SUMS"))
    check({p.name for p in directory.iterdir()} == expected, "Missing or unexpected release files")
    for path in directory.iterdir():
        check(path.is_file() and not path.is_symlink() and path.stat().st_size, f"Invalid asset {path.name}")
    check((directory / "LICENSE").read_bytes() == (ROOT / "LICENSE").read_bytes(), "Wrong project license")
    verify_source(source_archive, tracked=True)
    source_hash = sha256(source_archive)
    for platform in PLATFORMS:
        inspect_zip(directory / (platform + ".zip"), version, commit, source_hash)
    manifest = {
        "version": version, "tag": f"v{version}" if version != "0.0.0" else None, "commit": commit,
        "targets": targets, "source_snapshot_sha256": source_hash,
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
    parser.add_argument("--source-archive", type=Path)
    parser.add_argument("--directory", type=Path, default=Path("release"))
    args = parser.parse_args()
    check(re.fullmatch(VERSION, args.version), "Invalid version")
    if args.action == "linux":
        with tempfile.TemporaryDirectory() as temp:
            ubuntu_package(args.version, Path(temp))
    else:
        check(args.source_archive is not None, "Expected the separate CI source archive")
        seal(args.directory, args.version, args.commit, args.action == "verify", source_archive=args.source_archive)
