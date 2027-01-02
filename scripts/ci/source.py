"""Pack only reviewed source paths. CI compiles this exact snapshot on every target."""
import argparse
import gzip
import os
from pathlib import Path, PurePosixPath
import subprocess
import tarfile

ROOT = Path(__file__).resolve().parents[2]
TOP = {"CMakeLists.txt", "LICENSE", "README.md", "cmake/windows-dependencies.json",
       "include/MaoTL/LICENSE", ".github/workflows/ci.yml", ".github/workflows/release.yml"}
ICONS = "src/Gui/instance-icons/"
RESOURCES = {ICONS + name for name in (
    "instance_icons.qrc", "README.md", "Minecraft.png", "Forge.png", "NeoForge.png",
    "Fabric.png", "OptiFine.png", "LiteLoader.png", "Rift.png", "CleanroomLoader.png", "Quilt.png")}
THEME_IDS = (
    "zml.cloud-white", "zml.apricot-paper", "zml.material-mint",
    "zml.midnight-oled", "zml.arctic-frost", "zml.neon-cyber",
    "zml.meadow-blocks", "zml.amber-terminal", "zml.sakura-notes",
)
THEME_RESOURCES = {f"assets/themes/{theme}/{part}" for theme in THEME_IDS
                   for part in ("theme.json", "theme.qss", "logo.png")}
# The palette audit compares each public importable ZIP with its three built-in files.
THEME_PACKAGES = {f"docs/themes/{theme}.zip" for theme in THEME_IDS}
THEME_EXAMPLES = {f"docs/themes/examples/{name}" for name in (
    "example.wisteria.zip", "cloud-white.png", "wisteria.png", "checked-before.png", "checked-after.png")}
SANDBOX = {"sandbox/Cargo.toml", "sandbox/Cargo.lock", "sandbox/agent.py", "sandbox/src/lib.rs",
           "sandbox/ASM-LICENSE", "sandbox/Gson-LICENSE",
           *("sandbox/modrinth-sandbox/" + name for name in (
               "Cargo.toml", "LICENSE-MIT", "LICENSE-APACHE", "README.md", "src/lib.rs", "agent/build.gradle",
               "agent/src/main/java/com/modrinth/sandboxagent/SandboxAgent.java"))}
REQUIRED = {"assets/valley.png", "src/Render/shaders/wallpaper.vert", "src/Render/shaders/wallpaper.frag",
            "cmake/ZmlRenderer.cmake", "cmake/ZmlSandbox.cmake", *SANDBOX,
            "CMakeLists.txt", "LICENSE", "src/Main/main.cpp", "translations/zml_en.ts",
            "assets/zml-logo-rounded.svg", "assets/zml.png", "assets/zml.ico", "assets/material-buttons.qss",
            "tests/settings-assistant/fakes/qt6keychain/keychain.h", "packaging/zml.desktop",
            "packaging/arch/PKGBUILD", "packaging/rpm/zml.spec", "scripts/ci/native.sh",
            "scripts/ci/native-container.sh", *RESOURCES, *THEME_RESOURCES, *THEME_PACKAGES}
TOP.update(REQUIRED | THEME_EXAMPLES | {"docs/themes/青竹.qss", "assets/card-buttons.qss"})
SUFFIXES = {
    "include": {".hpp"}, "src": {".cpp", ".hpp", ".java", ".ui"}, "cmake": {".cmake"},
    "tests": {".cpp", ".hpp", ".java", ".py", ".cmake"}, "docs": {".md"},
    "scripts": {".py", ".sh", ".ps1"}, "translations": {".ts"},
}


def approved(name):
    path = PurePosixPath(name)
    if not path.parts or path.as_posix() != name or path.is_absolute() or "\\" in name:
        return False
    if name in TOP:
        return True
    if any(part.startswith(".") for part in path.parts):
        return False
    if name.startswith("sandbox/modrinth-sandbox/"):
        return ((name.startswith("sandbox/modrinth-sandbox/src/") and path.suffix == ".rs")
                or (name.startswith("sandbox/modrinth-sandbox/agent/src/main/java/") and path.suffix == ".java")
                or (name.startswith("sandbox/modrinth-sandbox/agent/src/main/resources/com/modrinth/sandboxagent/")
                    and path.match("method_*.csv")))
    return (path.suffix in SUFFIXES.get(path.parts[0], set())
            or (path.parts[0] == "tests" and path.name == "CMakeLists.txt"))


# These handoff fragments are already merged into translations/zml_en.ts.
# Keep the same boundary as the corresponding .patch files without allowing
# arbitrary .ts files under docs/.
ASSISTANT_HANDOFF_TRANSLATIONS = frozenset(
    f"docs/assistant-next-wave/{part}.ts" for part in ("01", "06", "07", "08", "09", "10", "11")
)


def source_files(*, worktree=False):
    def git(*args):
        return subprocess.check_output(["git", *args], cwd=ROOT)

    if os.environ.get("GITHUB_ACTIONS") == "true":
        if worktree:
            raise ValueError("CI requires a committed source snapshot")
        if git("rev-parse", "HEAD").decode().strip() != os.environ["GITHUB_SHA"]:
            raise ValueError("Checkout does not match the workflow commit")
        git("diff", "--quiet", "HEAD", "--")
    options = ["--others", "--exclude-standard"] if worktree else []
    paths = git("ls-files", "--cached", *options, "-z").decode().split("\0")
    deleted = set(git("ls-files", "--deleted", "-z").decode().split("\0")) if worktree else set()
    ignored = set(git("ls-files", "--cached", "--ignored", "--exclude-standard", "-z").decode().split("\0"))
    files = []
    for name in sorted(set(filter(None, paths))):
        if (name in deleted or name in ASSISTANT_HANDOFF_TRANSLATIONS or
                name.endswith((".orig", ".rej", ".patch"))):
            continue
        if not approved(name):
            if name.split("/")[0] in (*SUFFIXES, "sandbox"):
                raise ValueError(f"Review the new source path before packaging: {name}")
            continue
        file = ROOT / name
        if name in ignored or file.resolve() != file or not file.is_file():
            raise ValueError(f"Expected a regular source file: {name} (use --worktree for local changes)")
        files.append(name)
    return files


def verify_source(path, *, tracked=False):
    """Compare the archive with the checkout without extracting or executing it."""
    seen = set()
    with tarfile.open(path, "r:gz") as archive:
        for entry in archive:
            name = entry.name.removeprefix("zml/")
            if not entry.isfile() or name == entry.name or not approved(name) or name in seen:
                raise ValueError(f"Unexpected source entry: {entry.name}")
            file = ROOT / name
            if (file.resolve() != file or not file.is_file() or file.stat().st_size != entry.size
                    or file.read_bytes() != archive.extractfile(entry).read()):
                raise ValueError(f"Source differs from checkout: {name}")
            seen.add(name)
    if not REQUIRED <= seen or (tracked and seen != set(source_files())):
        raise ValueError("Source archive does not match the Git file list")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--verify", action="store_true", help="check an extracted snapshot without Git metadata")
    modes.add_argument("--worktree", action="store_true", help="include approved untracked sources and omit deletions locally")
    args = parser.parse_args()
    if args.verify:
        verify_source(args.archive)
        return
    files = source_files(worktree=args.worktree)
    if not REQUIRED.issubset(files):
        parser.error("Incomplete Git checkout")
    args.archive.parent.mkdir(parents=True, exist_ok=True)
    # Use a reproducible timestamp within ZIP's date range, including in western time zones.
    with args.archive.open("wb") as output, gzip.GzipFile(filename="", mode="wb", fileobj=output, mtime=0) as stream, \
            tarfile.open(fileobj=stream, mode="w") as archive:
        for name in files:
            info = archive.gettarinfo(str(ROOT / name), "zml/" + name)
            info.uid = info.gid = 0
            info.mtime = 946684800  # 2000-01-01 UTC
            info.uname = info.gname = ""
            info.mode = 0o755 if info.mode & 0o111 else 0o644
            with (ROOT / name).open("rb") as stream:
                archive.addfile(info, stream)
    print(f"Packed {len(files)} Git source files in {args.archive}")


if __name__ == "__main__":
    main()
