"""Offline regression checks for the release boundary. No API calls or Git writes."""
import hashlib
import json
import os
from pathlib import Path
import tarfile
import tempfile
import unittest
from unittest.mock import patch
import xml.etree.ElementTree as ET
import zipfile

import packages
import release
import source

COMMIT = "a" * 40
VERSION = "0.1.10"
TAG = "v" + VERSION
OWNER = release.REPOSITORY.split("/")[0]
ENV = dict(GITHUB_REPOSITORY=release.REPOSITORY, GITHUB_EVENT_NAME="push",
           GITHUB_REF_TYPE="tag", GITHUB_REF_PROTECTED="true", ZML_RELEASE_ENABLED="true",
           GITHUB_ACTOR=OWNER, GITHUB_TRIGGERING_ACTOR=OWNER, GITHUB_REF_NAME=TAG, GITHUB_SHA=COMMIT)
EVENT = dict(created=True, deleted=False, forced=False)


class Rules(unittest.TestCase):
    def test_release_notes_match_the_tag_and_keep_installation_details(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            notes = root / "docs/releases/v1.0.1.md"
            notes.parent.mkdir(parents=True)
            notes.write_text("## 本次修复\n\n保留对话。\n", encoding="utf-8")
            with patch.object(release, "__file__", str(root / "scripts/ci/release.py")):
                body = release.release_notes("v1.0.1", COMMIT)
                self.assertTrue(body.startswith("## 本次修复\n\n保留对话。\n\n## 安装与校验"))
                self.assertIn("SHA256SUMS", body)
                self.assertIn(COMMIT, body)
                self.assertNotIn("本次修复", release.release_notes("v1.0.2", COMMIT))

    def test_only_owner_new_protected_tag(self):
        self.assertEqual(release.release_identity(ENV, EVENT), (TAG, COMMIT))
        for key, value in dict(GITHUB_ACTOR="other", GITHUB_TRIGGERING_ACTOR="other",
                               GITHUB_REPOSITORY="elsewhere/fork", GITHUB_EVENT_NAME="pull_request",
                               GITHUB_REF_TYPE="branch", GITHUB_REF_PROTECTED="false",
                               ZML_RELEASE_ENABLED="", GITHUB_SHA="HEAD").items():
            with self.subTest(key=key), self.assertRaises(ValueError):
                release.release_identity({**ENV, key: value}, EVENT)
        for key in EVENT:
            with self.assertRaises(ValueError):
                release.release_identity(ENV, {**EVENT, key: not EVENT[key]})
        for bad in ("v0.0.0", "v00.1.0", "1.2.3", "v1.2", "v1.2.3-rc1", "v1.2.3\nx=y",
                    "v1.2.3$(id)", "v1.2.1000000000"):
            with self.subTest(tag=bad), self.assertRaises(ValueError):
                release.release_identity(dict(ENV, GITHUB_REF_NAME=bad), EVENT)

    def test_tag_must_still_point_to_a_default_branch_commit(self):
        target = {"object": {"type": "commit", "sha": COMMIT}}
        repo = {"default_branch": "master"}
        comparison = {"merge_base_commit": {"sha": COMMIT}}
        with patch.object(release, "api", side_effect=[
                {"object": {"type": "tag", "sha": "b" * 40}}, target, repo, comparison]):
            release.check_ref(TAG, COMMIT)
        with patch.object(release, "api", return_value=target), self.assertRaises(ValueError):
            release.check_ref(TAG, "b" * 40)
        with patch.object(release, "api", side_effect=[target, repo, {"merge_base_commit": {"sha": "c" * 40}}]):
            with self.assertRaises(ValueError):
                release.check_ref(TAG, COMMIT)

    def test_version_order_and_existing_draft(self):
        release.check_versions("v1.0.0", [dict(tag_name="v0.3.1", draft=False, prerelease=False)], expect_draft=False)
        previous = dict(tag_name="v0.1.9", draft=False, prerelease=False)
        release.check_versions(TAG, [previous], expect_draft=False)
        for other in ("0.1.10", "v0.1.10", "v0.2.0", "v1.0.0"):
            with self.assertRaises(ValueError):
                release.check_versions(TAG, [dict(previous, tag_name=other)], expect_draft=False)
        with self.assertRaises(ValueError):
            release.check_versions(TAG, [dict(previous, tag_name=TAG, draft=True)], expect_draft=False)

    def test_source_scope(self):
        for name in (*source.REQUIRED, "include/MaoTL/LICENSE", "scripts/ci/smoke-windows.ps1",
                     "docs/themes/青竹.qss", "sandbox/modrinth-sandbox/src/backend/linux/mod.rs",
                     "sandbox/modrinth-sandbox/agent/src/main/resources/com/modrinth/sandboxagent/method_673.csv"):
            self.assertTrue(source.approved(name))
        for name in (".aws/credentials", "build/windows-sdk/private.hpp", "src/.secret.cpp", "docs/../key.md",
                     "sandbox/target/debug/libzml_sandbox.a", "sandbox/agent.jar", "sandbox/.cargo/config.toml",
                     "sandbox/modrinth-sandbox/src/tokens.json", "src/Render/shaders/unreviewed.frag",
                     "src/mod.jar", "tests/accounts.json", "scripts/.env", "/src/path.cpp", "src//evil.cpp",
                     "src/Gui/instance-icons/private.png", "tests/private.h", "packaging/other.spec",
                     "tests/offline/LauncherScenarios.hpp.rej", "docs/next-wave/03-download-consumers.patch"):
            self.assertFalse(source.approved(name))

    def test_icon_dependencies_are_in_the_snapshot(self):
        qrc = ET.parse(source.ROOT / source.ICONS / "instance_icons.qrc")
        icons = {(source.ROOT / source.ICONS / entry.text).resolve().relative_to(source.ROOT).as_posix()
                 for entry in qrc.iter("file")}
        logos = {f"assets/themes/{theme}/logo.png" for theme in source.THEME_IDS}
        self.assertEqual(icons | {"assets/zml.png"} | logos,
                         {name for name in source.REQUIRED if name.endswith(".png")})

    def test_theme_snapshot(self):
        folders = source.ROOT / "assets/themes"
        self.assertEqual({p.name for p in folders.iterdir()}, set(source.THEME_IDS))
        self.assertEqual(len(source.THEME_IDS), 9)
        for theme in source.THEME_IDS:
            package = f"docs/themes/{theme}.zip"
            self.assertIn(package, source.REQUIRED)
            with zipfile.ZipFile(source.ROOT / package) as archive:
                self.assertEqual(sorted(archive.namelist()), ["logo.png", "theme.json", "theme.qss"])
                for part in archive.namelist():
                    path = f"assets/themes/{theme}/{part}"
                    self.assertIn(path, source.REQUIRED)
                    self.assertEqual(archive.read(part), (source.ROOT / path).read_bytes())
        for name in source.THEME_EXAMPLES:
            self.assertTrue(source.approved(name))
            self.assertTrue((source.ROOT / name).is_file())
        for name in ("assets/themes/custom/theme.json", "assets/themes/zml.cloud-white/notes.txt",
                     "docs/themes/other.zip", "docs/themes/examples/other.png"):
            self.assertFalse(source.approved(name))

    def test_local_snapshot_handles_deletions_without_changing_ci(self):
        with patch.dict(os.environ, {"GITHUB_ACTIONS": "true"}), self.assertRaisesRegex(ValueError, "CI"):
            source.source_files(worktree=True)
        with patch.dict(os.environ, {"GITHUB_ACTIONS": "false"}), \
                patch.object(source.subprocess, "check_output", side_effect=[
                    b"src/Main/main.cpp\0src/old.cpp\0tests/local.hpp.orig\0docs/tmp.patch\0",
                    b"src/old.cpp\0", b""]) as git:
            self.assertEqual(source.source_files(worktree=True), ["src/Main/main.cpp"])
            self.assertIn("--others", git.call_args_list[0].args[0])
            self.assertIn("--exclude-standard", git.call_args_list[0].args[0])

    def test_reproducible_zip_compatible_snapshot(self):
        with tempfile.TemporaryDirectory() as directory, \
                patch.object(source, "source_files", return_value=sorted(source.REQUIRED)):
            first = Path(directory) / "first.tar.gz"
            second = Path(directory) / "second.tar.gz"
            for path in (first, second):
                with patch("sys.argv", ["source.py", str(path)]), patch("builtins.print"):
                    source.main()
            self.assertEqual(first.read_bytes(), second.read_bytes())
            with tarfile.open(first) as archive:
                archive.extractall(directory, filter="data")
            with zipfile.ZipFile(Path(directory) / "check.zip", "w") as archive:
                archive.write(Path(directory) / "zml/LICENSE", "LICENSE")


class Bundle(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.directory = Path(temp.name) / "release"
        self.directory.mkdir()
        license_text = (packages.ROOT / "LICENSE").read_bytes()
        checkout = Path(temp.name) / "checkout"
        (checkout / "cmake").mkdir(parents=True)
        (checkout / "LICENSE").write_bytes(license_text)
        self.enterContext(patch.object(packages, "ROOT", checkout))
        digest = hashlib.sha256(b"test").hexdigest()
        sdk = json.dumps({"archives": [{"file": "qt.tar.xz", "directory": "qt", "sha256": digest}],
                          "jni": [{"file": "include/jni.h", "sha256": digest},
                                  {"file": "LICENSE", "sha256": digest}]})
        (checkout / "cmake/windows-dependencies.json").write_text(sdk)
        (self.directory / "LICENSE").write_bytes(license_text)
        self.snapshot = snapshot = Path(temp.name) / f"zml-source-{TAG}.tar.gz"
        self.enterContext(patch.object(source, "source_files", return_value=source.REQUIRED))
        with tarfile.open(snapshot, "w:gz") as archive:
            for name in sorted(source.REQUIRED):
                archive.add(source.ROOT / name, arcname="zml/" + name)
        (self.directory / f"zml_{VERSION}_amd64.deb").write_bytes(b"deb")
        self.native = [f"zml-{VERSION}-1-x86_64.pkg.tar.zst", f"zml-{VERSION}-1.fc44.x86_64.rpm",
                       f"zml-{VERSION}-1.el10.x86_64.rpm"]
        for name in self.native:
            (self.directory / name).write_bytes(name.encode())
        for folder, exe in packages.PLATFORMS.items():
            with zipfile.ZipFile(self.directory / (folder + ".zip"), "w") as archive:
                info = zipfile.ZipInfo(folder + "/" + exe)
                info.external_attr = 0o100755 << 16
                archive.writestr(info, "binary")
                archive.writestr(folder + "/LICENSE", license_text)
                archive.writestr(folder + "/zml-version.txt", VERSION + "\n")
                archive.writestr(folder + "/SOURCE.txt", packages.source_reference(COMMIT, packages.sha256(snapshot)))
                archive.writestr(folder + "/Privacy.md", "test")
                if exe == "zml":
                    extras = ["INSTALL.txt", "licenses/MaoTL-LICENSE", "SandboxAgent.jar",
                              *("licenses/modrinth-sandbox/" + name for name in packages.SANDBOX_NOTICES),
                              *(f"licenses/{name}.txt" for name in packages.LINUX_LIBRARIES)]
                else:
                    archive.writestr(folder + "/windows-dependencies.json", sdk)
                    extras = ["build-info.json", "THIRD-PARTY-NOTICES.txt", "licenses/MaoTL/LICENSE",
                              "licenses/gcc-runtime/copyright", "licenses/mingw-w64/copyright",
                              "licenses/qt/LICENSE", "licenses/openjdk-jni/LICENSE"]
                for name in extras:
                    archive.writestr(folder + "/" + name, "test")
        packages.seal(self.directory, VERSION, COMMIT, source_archive=self.snapshot)

    def test_linux_zip_needs_agent_and_licenses(self):
        path = self.directory / "zml-linux-x64.zip"
        with zipfile.ZipFile(path) as archive:
            files = {name: archive.read(name) for name in archive.namelist()}
        for missing in ("SandboxAgent.jar", "licenses/modrinth-sandbox/ASM-LICENSE"):
            with self.subTest(missing=missing), zipfile.ZipFile(path, "w") as archive:
                for name, data in files.items():
                    if name != "zml-linux-x64/" + missing:
                        archive.writestr(name, data)
                with self.assertRaisesRegex(ValueError, "Unexpected"):
                    packages.check_inventory(archive, "zml-linux-x64")

    def test_native_packages_required_and_bound_to_manifest(self):
        manifest = json.loads((self.directory / "manifest.json").read_text())
        for name in self.native:
            with self.subTest(package=name):
                path = self.directory / name
                self.assertIn(name, manifest["targets"])
                self.assertEqual(manifest["assets"][name]["sha256"], packages.sha256(path))
                path.unlink()
                with self.assertRaisesRegex(ValueError, "Missing"):
                    packages.seal(self.directory, VERSION, COMMIT, verify=True, source_archive=self.snapshot)
                path.write_bytes(b"changed")
                with self.assertRaisesRegex(ValueError, "manifest"):
                    packages.seal(self.directory, VERSION, COMMIT, verify=True, source_archive=self.snapshot)
                path.write_bytes(name.encode())

    def test_manifest_enforces_commit_bytes_and_allowlist(self):
        packages.seal(self.directory, VERSION, COMMIT, verify=True, source_archive=self.snapshot)
        with self.assertRaises(ValueError):
            packages.seal(self.directory, VERSION, "b" * 40, verify=True, source_archive=self.snapshot)
        secret = self.directory / ".env"
        secret.touch()
        with self.assertRaises(ValueError):
            packages.seal(self.directory, VERSION, COMMIT, verify=True, source_archive=self.snapshot)
        secret.unlink()
        (self.directory / f"zml_{VERSION}_amd64.deb").write_bytes(b"changed")
        with self.assertRaises(ValueError):
            packages.seal(self.directory, VERSION, COMMIT, verify=True, source_archive=self.snapshot)

    def test_wrong_version_or_unsafe_zip(self):
        archive = self.directory / "zml-linux-x64.zip"
        source_hash = packages.sha256(self.snapshot)
        with self.assertRaises(ValueError):
            packages.inspect_zip(archive, "0.1.9", COMMIT, source_hash)
        with zipfile.ZipFile(archive, "a") as package:
            package.writestr("zml-linux-x64/../data", "x")
        with self.assertRaises(ValueError):
            packages.inspect_zip(archive, VERSION, COMMIT, source_hash)

    def test_source_must_match_the_checkout(self):
        with patch.object(source, "source_files", return_value=source.REQUIRED | {"README.md"}):
            with self.assertRaises(ValueError):
                packages.seal(self.directory, VERSION, COMMIT, verify=True, source_archive=self.snapshot)
        with tarfile.open(self.snapshot, "w:gz") as archive:
            archive.add(source.ROOT / "LICENSE", arcname="zml/src/Main/main.cpp")
        with self.assertRaisesRegex(ValueError, "differs from checkout"):
            packages.seal(self.directory, VERSION, COMMIT, verify=True, source_archive=self.snapshot)

    def test_source_payload_is_not_a_release_asset_or_zip_member(self):
        self.assertNotIn(self.snapshot.name, json.loads((self.directory / "manifest.json").read_text())["assets"])
        for platform in packages.PLATFORMS:
            with zipfile.ZipFile(self.directory / (platform + ".zip")) as archive:
                self.assertFalse(any("/sources/" in name for name in archive.namelist()))
                self.assertIn(platform + "/SOURCE.txt", archive.namelist())
        extra = self.directory / self.snapshot.name
        extra.write_bytes(self.snapshot.read_bytes())
        with self.assertRaisesRegex(ValueError, "Missing or unexpected"):
            packages.seal(self.directory, VERSION, COMMIT, verify=True, source_archive=self.snapshot)
        extra.unlink()
        with zipfile.ZipFile(self.directory / "zml-windows-x64.zip", "a") as archive:
            archive.writestr("zml-windows-x64/sources/qt.tar.xz", "test")
        with self.assertRaisesRegex(ValueError, "Unexpected zml-windows-x64 contents"):
            packages.seal(self.directory, VERSION, COMMIT, verify=True, source_archive=self.snapshot)

    def test_private_file_inside_a_zip_is_rejected(self):
        with zipfile.ZipFile(self.directory / "zml-windows-x64.zip", "a") as archive:
            archive.writestr("zml-windows-x64/zml/onlineProfiles.json", "[]")
        with self.assertRaisesRegex(ValueError, "Unexpected zml-windows-x64 contents"):
            packages.seal(self.directory, VERSION, COMMIT, verify=True, source_archive=self.snapshot)

    def test_only_publish_after_github_matches_every_asset(self):
        base = f"https://github.com/{release.REPOSITORY}/releases/"
        assets = [dict(name=p.name, size=p.stat().st_size, state="uploaded", digest="sha256:" + packages.sha256(p),
                       browser_download_url=base + f"download/{TAG}/{p.name}") for p in self.directory.iterdir()]
        draft = dict(tag_name=TAG, id=7, html_url=base + "tag/" + TAG, draft=True, prerelease=False, assets=assets)
        for tamper in (True, False):
            current = json.loads(json.dumps(draft))
            if tamper:
                current["assets"][0]["digest"] = None
            title = f"ZML {TAG} · Bug Fix"
            body = f"# {title}\n\n{TAG}" if not tamper else TAG
            with patch.object(release, "release_notes", return_value=body), \
                 patch("builtins.print"), patch.object(release, "preflight", side_effect=[None, current]), \
                 patch.object(release.subprocess, "run") as create, \
                 patch.object(release, "api", return_value=dict(draft, draft=False)) as publish:
                if tamper:
                    with self.assertRaises(ValueError):
                        release.publish(TAG, COMMIT, self.directory, source_archive=self.snapshot)
                    publish.assert_not_called()
                else:
                    release.publish(TAG, COMMIT, self.directory, source_archive=self.snapshot)
                    publish.assert_called_once()
                    self.assertIn("draft=false", publish.call_args.args)
                args = create.call_args.args[0]
                self.assertEqual(args[args.index("--title") + 1], f"ZML {TAG}" if tamper else title)
                self.assertEqual(args[args.index("--notes") + 1], TAG)
                self.assertIn("--verify-tag", create.call_args.args[0])
                self.assertIn("--draft", create.call_args.args[0])
