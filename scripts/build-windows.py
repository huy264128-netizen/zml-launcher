#!/usr/bin/env python3
"""Build a pinned static Windows x64 SDK, ZML, and a portable ZIP on Linux."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
MANIFEST = ROOT / "cmake/windows-dependencies.json"
TOOLCHAIN = ROOT / "cmake/toolchains/windows-mingw-x64.cmake"
SYSTEM_DLLS = set("advapi32 authz bcrypt comdlg32 crypt32 d3d11 d3d12 dnsapi dwmapi dwrite dxgi "
                  "gdi32 imm32 iphlpapi kernel32 mpr mscms ncrypt netapi32 ntdll ole32 oleaut32 secur32 "
                  "setupapi shcore shell32 shlwapi user32 userenv uxtheme version winhttp winmm "
                  "ws2_32 wtsapi32 ucrtbase msvcrt xmllite".split())


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def download(entry, directory):
    path = directory / entry["file"]
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.is_symlink() or not path.resolve().is_relative_to(directory.resolve()):
        raise RuntimeError(f"Unexpected dependency path: {path}")
    if path.exists():
        if digest(path) != entry["sha256"]:
            raise RuntimeError(f"Checksum mismatch: {path}; remove this cache file and retry")
        return path
    temporary = path.with_name(path.name + ".part")
    print(f"Download {entry['file']}", flush=True)
    subprocess.run(["curl", "--fail", "--location", "--proto", "=https", "--retry", "3", "--connect-timeout", "20",
                    "--max-time", "600", "--output", str(temporary), entry["url"]], check=True)
    if digest(temporary) != entry["sha256"]:
        raise RuntimeError(f"Checksum mismatch: {temporary}")
    temporary.replace(path)
    return path


class Build:
    def __init__(self, args):
        self.args = args
        self.sdk = args.sdk_dir.resolve()
        self.prefix = self.sdk / "prefix"
        self.app = args.build_dir.resolve()
        self.manifest = json.loads(MANIFEST.read_text())
        self.sdk.mkdir(parents=True, exist_ok=True)
        self.common = ["-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release", "-DBUILD_SHARED_LIBS=OFF",
                       f"-DCMAKE_TOOLCHAIN_FILE={TOOLCHAIN}", f"-DZML_WINDOWS_PREFIX={self.prefix}",
                       f"-DCMAKE_INSTALL_PREFIX={self.prefix}"]

    def run(self, label, command):
        log = self.sdk / (label + ".log")
        print(f"{label} (log: {log})", flush=True)
        with log.open("w") as stream:
            result = subprocess.run([str(arg) for arg in command], cwd=ROOT,
                                    stdout=stream, stderr=subprocess.STDOUT)
        if result.returncode:
            print("\n".join(log.read_text(errors="replace").splitlines()[-70:]), file=sys.stderr)
            raise RuntimeError(f"{label} failed: {log}")

    def dependency(self, name, directory, options):
        build = self.sdk / name
        self.run(name + "-configure", ["cmake", "-S", self.sdk / "sources" / directory,
                                      "-B", build, *self.common, *options])
        self.run(name + "-build", ["cmake", "--build", build, "--parallel", self.args.jobs])
        self.run(name + "-install", ["cmake", "--install", build])

    def prepare_host(self):
        # Match Qt's Linux installer layout. Never restore extracted tools from CI caches.
        host = self.sdk / "qt-host"
        if host.exists():
            raise RuntimeError(f"{host} already exists, pass it to --qt-host-path or use a fresh --sdk-dir")
        with tempfile.TemporaryDirectory(dir=self.sdk, prefix="host-") as temporary:
            for entry in self.manifest["host"]:
                package = download(entry, self.sdk / "downloads")
                self.run(entry["file"] + "-extract", ["bsdtar", "-xf", package, "-C",
                         Path(temporary) / entry["directory"]])
            self.check_host(Path(temporary))
            Path(temporary).rename(host)
        print(f"Qt host tools: {host}")

    def check_host(self, host):
        qtpaths = next((path for path in [host / "bin/qtpaths", host / "lib/qt6/bin/qtpaths",
                                         host / "bin/qtpaths6"] if path.is_file()), None)
        if qtpaths is None:
            raise RuntimeError(f"Qt host tools missing below {host}; set --qt-host-path")
        version = subprocess.check_output([str(qtpaths), "--qt-version"], text=True).strip()
        if version != self.manifest["qt_version"]:
            raise RuntimeError(f"Host Qt must be {self.manifest['qt_version']}; found {version}")
        return version

    def build_sdk(self):
        version = self.check_host(self.args.qt_host_path)
        sources = self.sdk / "sources"
        sources.mkdir(exist_ok=True)
        for entry in self.manifest["archives"]:
            archive = download(entry, self.sdk / "downloads")
            if not (sources / entry["directory"]).exists():
                with tarfile.open(archive) as stream:
                    stream.extractall(sources, filter="data")
        for entry in self.manifest["jni"]:
            download(entry, self.sdk / "jni")
        self.dependency("qtbase", "qtbase-everywhere-src-" + version, [
            f"-DQT_HOST_PATH={self.args.qt_host_path}", "-DBUILD_WITH_PCH=OFF",
            "-DQT_BUILD_EXAMPLES=OFF", "-DQT_BUILD_TESTS=OFF", "-DFEATURE_static_runtime=ON",
            "-DINPUT_opengl=no", "-DFEATURE_opengl=OFF", "-DFEATURE_opengl_dynamic=OFF",
            "-DFEATURE_icu=OFF", "-DFEATURE_dbus=OFF",
            "-DFEATURE_system_zlib=OFF", "-DFEATURE_system_png=OFF", "-DFEATURE_system_jpeg=OFF",
            "-DFEATURE_system_pcre2=OFF", "-DFEATURE_system_harfbuzz=OFF", "-DFEATURE_system_freetype=OFF",
            "-DFEATURE_schannel=ON", "-DFEATURE_openssl=OFF", "-DFEATURE_zstd=OFF",
            "-DFEATURE_sql=OFF", "-DFEATURE_printsupport=OFF", "-DFEATURE_testlib=OFF"])
        self.dependency("qtnetworkauth", "qtnetworkauth-everywhere-src-" + version,
                        [f"-DQT_HOST_PATH={self.args.qt_host_path}", "-DQT_BUILD_TESTS=OFF", "-DQT_BUILD_EXAMPLES=OFF"])
        self.dependency("qtkeychain", "qtkeychain-0.18.0", [f"-DQT_HOST_PATH={self.args.qt_host_path}",
                        "-DBUILD_TRANSLATIONS=OFF",
                        "-DBUILD_TESTING=OFF", "-DBUILD_TEST_APPLICATION=OFF", "-DBUILD_QTQUICK_DEMO=OFF"])
        self.dependency("zlib", "zlib-1.4", ["-DZLIB_BUILD_SHARED=OFF", "-DZLIB_BUILD_TESTING=OFF"])
        # zlib 1.4 names its MinGW static archive libzs.a; FindZLIB and zlib.pc use libz.a.
        shutil.copy2(self.prefix / "lib/libzs.a", self.prefix / "lib/libz.a")
        disabled = ["BZip2", "LZMA", "LZO", "LZ4", "ZSTD", "LIBB2", "OPENSSL", "MBEDTLS",
                    "NETTLE", "ICONV", "LIBXML2", "EXPAT", "WIN32_XMLLITE", "PCREPOSIX",
                    "PCRE2POSIX", "ACL", "XATTR", "TEST", "TAR", "CPIO", "CAT", "UNZIP"]
        self.dependency("libarchive", "libarchive-3.8.9",
                        ["-DENABLE_ZLIB=ON", *[f"-DENABLE_{feature}=OFF" for feature in disabled]])

    def build_app(self):
        self.run("zml-configure", ["cmake", "-S", ROOT, "-B", self.app, *self.common,
                 f"-DQT_HOST_PATH={self.args.qt_host_path}", f"-DZML_TARGET_JAVA_HOME={self.sdk / 'jni'}",
                 f"-DZML_RELEASE_VERSION={self.args.release_version}",
                 "-DZML_STATIC_MINGW_RUNTIME=ON", "-DZML_STATIC_LIBARCHIVE=ON"])
        self.run("zml-build", ["cmake", "--build", self.app, "--parallel", self.args.jobs])

    def package(self):
        exe = self.app / "zml.exe"
        if not exe.is_file():
            raise RuntimeError(f"Executable missing: {exe}")
        pe = subprocess.check_output(["x86_64-w64-mingw32-objdump", "-p", str(exe)], text=True)
        if ("file format pei-x86-64" not in pe or not re.search(r"^Subsystem\s+00000002\b", pe, re.M)
                or not re.search(r"^Magic\s+020b\b", pe, re.M)):
            raise RuntimeError("Expected a PE32+ x64 Windows GUI application")
        if "NvOptimusEnablement" not in pe:
            raise RuntimeError("NvOptimusEnablement missing from PE export table")
        imports = re.findall(r"DLL Name:\s*(\S+)", pe)
        # This SDK uses static Qt, zlib, LibArchive, QtKeychain and MinGW runtimes.
        unexpected = [dll for dll in imports if not dll.lower().startswith(("api-ms-win-", "ext-ms-win-"))
                      and dll.lower().removesuffix(".dll") not in SYSTEM_DLLS]
        if unexpected:
            raise RuntimeError(f"Non-system dynamic dependency must be packaged or linked statically: {unexpected}")
        # Never distribute files left behind by an earlier build or a test run.
        with tempfile.TemporaryDirectory(dir=self.app, prefix="package-") as staging:
            self.write_package(Path(staging), exe, imports)

    def write_package(self, out, exe, imports):
        shutil.copy2(exe, out / "zml.exe")
        marker = self.app / "zml-version.txt"
        version = marker.read_text(encoding="ascii").strip() if marker.is_file() else ""
        if not re.fullmatch(r"(?:0|[1-9][0-9]{0,8})(?:\.(?:0|[1-9][0-9]{0,8})){2}", version):
            raise RuntimeError("Invalid launcher version marker, rebuild the app before packaging")
        (out / "zml-version.txt").write_text(version + "\n", encoding="ascii")
        shutil.copy2(ROOT / "LICENSE", out / "LICENSE")
        shutil.copy2(ROOT / "docs/Privacy.md", out / "Privacy.md")
        shutil.copy2(MANIFEST, out / MANIFEST.name)
        source_commit = self.args.source_commit
        (out / "THIRD-PARTY-NOTICES.txt").write_text(
            "ZML Launcher is an unofficial launcher for Minecraft: Java Edition.\n"
            "Mojang and Microsoft do not approve, endorse, or associate with this project.\n\n"
            "Maintainer: huy264128-netizen (https://github.com/huy264128-netizen/zml-launcher)\n"
            "ZML Launcher is distributed under GPL-3.0-only.\n"
            "Static components: Qt Base/NetworkAuth 6.12.0 (GPLv3 and component licenses),\n"
            "QtKeychain 0.18.0 (BSD-3-Clause), zlib 1.4 (Zlib),\n"
            "LibArchive 3.8.9 (BSD and component licenses), MinGW GCC runtime (GCC runtime exception).\n"
            "JNI headers: OpenJDK 17.0.17+10 (GPLv2 with Classpath exception).\n"
            + ("See SOURCE.txt and windows-dependencies.json for exact corresponding sources and build scripts.\n"
               if source_commit else "See sources/ for the exact dependency sources, licenses, and build scripts.\n")
            + "aria2 and the game JVM are separate programs, not embedded in this executable.\n",
            encoding="utf-8")
        sources = out / "sources"
        if not source_commit:
            sources.mkdir(exist_ok=True)
        for entry in self.manifest["archives"]:
            archive = download(entry, self.sdk / "downloads")
            if not source_commit:
                shutil.copy2(archive, sources / entry["file"])
            # Read only license files from the verified archive, never from an old SDK tree.
            found = False
            with tarfile.open(archive) as package:
                for item in package:
                    path = Path(item.name)
                    if (not item.isfile() or path.parts[0] != entry["directory"]
                            or not re.fullmatch(r"(COPYING|LICENSE|LICENSES/[\w.+-]+\.txt)",
                                                path.relative_to(entry["directory"]).as_posix())):
                        continue
                    destination = out / "licenses" / path
                    destination.parent.mkdir(parents=True, exist_ok=True)
                    destination.write_bytes(package.extractfile(item).read())
                    found = True
            if not found:
                raise RuntimeError(f"No license found in {archive}")
        for component, names in {
            "mingw-w64": ["doc/mingw-w64-common/copyright", "licenses/mingw-w64-crt/COPYING.MinGW-w64.txt",
                          "licenses/mingw-w64-crt/COPYING.MinGW-w64-runtime.txt"],
            "gcc-runtime": ["doc/gcc-mingw-w64-base/copyright", "licenses/libgcc/RUNTIME.LIBRARY.EXCEPTION"],
            "MaoTL": [ROOT / "include/MaoTL/LICENSE"],
        }.items():
            directory = out / "licenses" / component
            directory.mkdir(parents=True)
            for name in names:
                path = Path("/usr/share") / name
                if path.is_file():
                    shutil.copyfile(path, directory / path.name)
            if not any(directory.iterdir()):
                raise RuntimeError(f"License text unavailable for {component}")
        for entry in self.manifest["jni"]:
            header = download(entry, self.sdk / "jni")
            if source_commit and entry["file"].startswith("include/"):
                continue
            destination = (out / "licenses" if source_commit else sources) / "openjdk-jni" / entry["file"]
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(header, destination)
        if self.args.source_archive:
            subprocess.run([sys.executable, ROOT / "scripts/ci/source.py", "--verify",
                            self.args.source_archive], check=True)
            if source_commit:
                sys.path.insert(0, str(ROOT / "scripts/ci"))
                from packages import source_reference
                (out / "SOURCE.txt").write_bytes(source_reference(source_commit, digest(self.args.source_archive)))
            else:
                shutil.copyfile(self.args.source_archive, sources / "zml-source.tar.gz")
        elif source_commit:
            raise RuntimeError("Binary-only CI packaging requires the exact source archive")
        else:
            subprocess.run([sys.executable, ROOT / "scripts/ci/source.py", sources / "zml-source.tar.gz"], check=True)
        (out / "build-info.json").write_text(json.dumps({
            "compiler": subprocess.check_output(["x86_64-w64-mingw32-g++", "--version"], text=True).splitlines()[0],
            "imports": imports, "exe_sha256": digest(exe),
            "build_command": f"python3 scripts/build-windows.py --jobs 4 --release-version {version}"}, indent=2) + "\n")
        destination = self.app / "zml-windows-x64.zip"
        temporary = destination.with_suffix(".zip.part")
        # Source snapshots can carry the Unix epoch. ZIP dates begin in 1980.
        with zipfile.ZipFile(temporary, "w", zipfile.ZIP_DEFLATED, strict_timestamps=False) as archive:
            for path in sorted(out.rglob("*")):
                if path.is_file():
                    archive.write(path, "zml-windows-x64/" + path.relative_to(out).as_posix())
        temporary.replace(destination)
        print(f"Package: {destination}\nSHA-256: {digest(destination)}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stage", choices=["all", "host", "sdk", "app", "package"], default="all")
    parser.add_argument("--sdk-dir", type=Path, default=ROOT / "build/windows-sdk")
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build/windows-x64")
    parser.add_argument("--qt-host-path", type=Path, default=Path("/usr"))
    parser.add_argument("--source-archive", type=Path, help="exact source snapshot used by this build")
    parser.add_argument("--source-commit", help="immutable public Git commit; omit bundled sources from the ZIP")
    parser.add_argument("--release-version", default="0.0.0", help="stable major.minor.patch for the app build")
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    if args.source_commit and (not re.fullmatch(r"[0-9a-f]{40}", args.source_commit) or not args.source_archive):
        parser.error("--source-commit requires a full SHA and --source-archive")
    if sys.version_info < (3, 12) or args.jobs < 1:
        parser.error("Python 3.12+ and a positive --jobs value are required")
    for tool in ["cmake", "ninja", "curl", "javac", "x86_64-w64-mingw32-g++", "x86_64-w64-mingw32-objdump"]:
        if not shutil.which(tool):
            parser.error(f"Required program missing: {tool}")
    args.qt_host_path = args.qt_host_path.resolve()
    build = Build(args)
    if args.stage == "host":
        if not shutil.which("bsdtar"):
            parser.error("Required program missing: bsdtar (libarchive-tools)")
        build.prepare_host()
    if args.stage in ("all", "sdk"):
        build.build_sdk()
    if args.stage in ("all", "app"):
        build.build_app()
    if args.stage in ("all", "package"):
        build.package()


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, subprocess.CalledProcessError) as error:
        print(error, file=sys.stderr)
        sys.exit(1)
