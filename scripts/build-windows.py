#!/usr/bin/env python3
"""Build a pinned, static Windows x64 SDK, ZML, and a source-inclusive ZIP on Linux."""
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
                  "gdi32 imm32 iphlpapi kernel32 mscms ncrypt netapi32 ntdll ole32 oleaut32 secur32 "
                  "setupapi shcore shell32 shlwapi user32 userenv uxtheme version winhttp winmm "
                  "ws2_32 wtsapi32 ucrtbase msvcrt".split())


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def download(entry, directory):
    path = directory / entry["file"]
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.exists():
        if digest(path) != entry["sha256"]:
            raise RuntimeError(f"Checksum mismatch: {path}; remove this cache file and retry")
        return path
    temporary = path.with_name(path.name + ".part")
    print(f"Download {entry['file']}", flush=True)
    subprocess.run(["curl", "--fail", "--location", "--retry", "3", "--connect-timeout", "20",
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

    def build_sdk(self):
        host = self.args.qt_host_path
        qtpaths = next((path for path in [host / "bin/qtpaths", host / "lib/qt6/bin/qtpaths",
                                         host / "bin/qtpaths6"] if path.is_file()), None)
        if qtpaths is None:
            raise RuntimeError(f"Qt host tools missing below {host}; set --qt-host-path")
        version = subprocess.check_output([str(qtpaths), "--qt-version"], text=True).strip()
        if version != self.manifest["qt_version"]:
            raise RuntimeError(f"Host Qt must be {self.manifest['qt_version']}; found {version}")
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
        self.dependency("qtkeychain", "qtkeychain-0.18.0", ["-DBUILD_TRANSLATIONS=OFF",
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
                 "-DZML_STATIC_MINGW_RUNTIME=ON", "-DZML_STATIC_LIBARCHIVE=ON"])
        self.run("zml-build", ["cmake", "--build", self.app, "--parallel", self.args.jobs])

    def package(self):
        exe = self.app / "zml.exe"
        if not exe.is_file():
            raise RuntimeError(f"Executable missing: {exe}")
        pe = subprocess.check_output(["x86_64-w64-mingw32-objdump", "-p", str(exe)], text=True)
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
        shutil.copy2(ROOT / "LICENSE", out / "LICENSE")
        shutil.copy2(ROOT / "docs/Privacy.md", out / "Privacy.md")
        shutil.copy2(MANIFEST, out / MANIFEST.name)
        (out / "THIRD-PARTY-NOTICES.txt").write_text(
            "ZML Launcher is an unofficial launcher for Minecraft: Java Edition.\n"
            "Mojang and Microsoft do not approve, endorse, or associate with this project.\n\n"
            "Maintainer: huy264128-netizen (https://github.com/huy264128-netizen/zml-launcher)\n"
            "ZML Launcher is distributed under GPL-3.0-only.\n"
            "Static components: Qt Base/NetworkAuth 6.12.0 (GPLv3 and component licenses),\n"
            "QtKeychain 0.18.0 (BSD-3-Clause), zlib 1.4 (Zlib),\n"
            "LibArchive 3.8.9 (BSD and component licenses), MinGW GCC runtime (GCC runtime exception).\n"
            "JNI headers: OpenJDK 17.0.17+10 (GPLv2 with Classpath exception).\n"
            "See sources/ for the exact dependency sources, licenses, and build scripts.\n"
            "aria2 and the game JVM are separate programs, not embedded in this executable.\n",
            encoding="utf-8")
        sources = out / "sources"
        sources.mkdir(exist_ok=True)
        for entry in self.manifest["archives"]:
            archive = download(entry, self.sdk / "downloads")
            shutil.copy2(archive, sources / entry["file"])
            source = self.sdk / "sources" / entry["directory"]
            # Keep license texts accessible without unpacking the source archives.
            if (source / "LICENSES").is_dir():
                shutil.copytree(source / "LICENSES", out / "licenses" / entry["directory"], dirs_exist_ok=True)
            for name in ["COPYING", "LICENSE"]:
                if (source / name).is_file():
                    destination = out / "licenses" / entry["directory"] / name
                    destination.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copy2(source / name, destination)
        for package in ["mingw-w64-crt", "mingw-w64-winpthreads", "libgcc", "libstdc++"]:
            license_dir = Path("/usr/share/licenses") / package
            if license_dir.is_dir():
                shutil.copytree(license_dir, out / "licenses" / package, dirs_exist_ok=True)
        for entry in self.manifest["jni"]:
            header = download(entry, self.sdk / "jni")
            destination = sources / "openjdk-jni" / entry["file"]
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(header, destination)
        with tarfile.open(sources / "zml-source.tar.gz", "w:gz") as archive:
            for name in ["src", "include", "cmake", "scripts", "docs", "tests", "CMakeLists.txt", "README.md", "LICENSE"]:
                root = ROOT / name
                for path in sorted(root.rglob("*")) if root.is_dir() else [root]:
                    relative = path.relative_to(ROOT)
                    if path.is_symlink():
                        raise RuntimeError(f"Unexpected source symlink: {relative}")
                    if path.is_dir():
                        continue
                    if (path.name not in {"CMakeLists.txt", "LICENSE"}
                            and path != MANIFEST
                            and path.suffix not in {".cpp", ".hpp", ".java", ".cmake", ".py", ".md", ".ui"}):
                        raise RuntimeError(f"Review unexpected source file before packaging: {relative}")
                    archive.add(path, arcname="zml/" + relative.as_posix(), recursive=False)
        (out / "build-info.json").write_text(json.dumps({
            "compiler": subprocess.check_output(["x86_64-w64-mingw32-g++", "--version"], text=True).splitlines()[0],
            "imports": imports, "exe_sha256": digest(exe),
            "build_command": "python3 scripts/build-windows.py --jobs 4"}, indent=2) + "\n")
        destination = self.app / "zml-windows-x64.zip"
        temporary = destination.with_suffix(".zip.part")
        with zipfile.ZipFile(temporary, "w", zipfile.ZIP_DEFLATED) as archive:
            for path in sorted(out.rglob("*")):
                if path.is_file():
                    archive.write(path, "zml-windows-x64/" + path.relative_to(out).as_posix())
        temporary.replace(destination)
        print(f"Package: {destination}\nSHA-256: {digest(destination)}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stage", choices=["all", "sdk", "app", "package"], default="all")
    parser.add_argument("--sdk-dir", type=Path, default=ROOT / "build/windows-sdk")
    parser.add_argument("--build-dir", type=Path, default=ROOT / "build/windows-x64")
    parser.add_argument("--qt-host-path", type=Path, default=Path("/usr"))
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    if sys.version_info < (3, 12) or args.jobs < 1:
        parser.error("Python 3.12+ and a positive --jobs value are required")
    for tool in ["cmake", "ninja", "curl", "javac", "x86_64-w64-mingw32-g++", "x86_64-w64-mingw32-objdump"]:
        if not shutil.which(tool):
            parser.error(f"Required program missing: {tool}")
    build = Build(args)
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
