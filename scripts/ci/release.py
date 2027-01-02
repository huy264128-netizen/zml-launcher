"""Validate the tag again on the publication runner. Never run downloaded code here."""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from urllib.parse import quote

from packages import VERSION, check, seal, sha256

REPOSITORY = "huy264128-netizen/zml-launcher"


def api(path, *options):
    endpoint = f"repos/{REPOSITORY}/{path}".rstrip("/")
    return json.loads(subprocess.check_output(["gh", "api", endpoint, *options]))


def release_identity(env, event):
    check(env["GITHUB_REPOSITORY"] == REPOSITORY and env["GITHUB_EVENT_NAME"] == "push"
          and env["GITHUB_REF_TYPE"] == "tag" and env["GITHUB_REF_PROTECTED"] == "true"
          and env["ZML_RELEASE_ENABLED"] == "true"
          and env["GITHUB_ACTOR"] == env["GITHUB_TRIGGERING_ACTOR"] == REPOSITORY.split("/")[0]
          and event["created"] and not event["deleted"] and not event["forced"], "Unauthorized release")
    tag, commit = env["GITHUB_REF_NAME"], env["GITHUB_SHA"]
    check(re.fullmatch("v" + VERSION, tag) and tag != "v0.0.0" and re.fullmatch("[0-9a-f]{40}", commit),
          "Expected a new vX.Y.Z tag, excluding the development version")
    return tag, commit


def check_ref(tag, commit):
    obj = api(f"git/ref/tags/{tag}")["object"]
    if obj["type"] == "tag":  # One annotated tag pointing directly to a commit.
        obj = api(f"git/tags/{obj['sha']}")["object"]
    check(obj["type"] == "commit" and obj["sha"] == commit, "Tag moved or has an unexpected target")
    branch = quote(api("")["default_branch"], safe="")
    comparison = api(f"compare/{commit}...{branch}?per_page=1")
    check(comparison["merge_base_commit"]["sha"] == commit, "Tag is outside the default branch")


def check_versions(tag, releases, *, expect_draft):
    def number(name):
        return tuple(map(int, name.removeprefix("v").split(".")))

    drafts = []
    for release in releases:
        name = release["tag_name"]
        if release["draft"]:
            if name == tag:
                drafts.append(release)
        elif name == tag:
            raise ValueError("Release already exists")
        elif not release["prerelease"] and re.fullmatch("v?" + VERSION, name):
            check(number(tag) > number(name), "Version must increase")
    check(len(drafts) == int(expect_draft), "Unexpected release draft, inspect it before retrying")
    if drafts:
        return drafts[0]


def preflight(tag, commit, *, expect_draft=False):
    check_ref(tag, commit)
    pages = api("releases?per_page=100", "--paginate", "--slurp")
    return check_versions(tag, (item for page in pages for item in page), expect_draft=expect_draft)


def verify_assets(directory, assets):
    files = {p.name: p for p in directory.iterdir()}
    check(len(assets) == len(files) and {a["name"] for a in assets} == set(files), "Unexpected assets")
    for asset in assets:
        path = files[asset["name"]]
        check(asset["state"] == "uploaded" and asset["size"] == path.stat().st_size
              and asset.get("digest") == "sha256:" + sha256(path), f"Invalid GitHub asset: {path.name}")


def release_notes(tag, commit):
    path = Path(__file__).resolve().parents[2] / "docs" / "releases" / f"{tag}.md"
    changes = path.read_text(encoding="utf-8").strip() if path.is_file() else ""
    heading = f"{changes}\n\n## 安装与校验\n\n" if changes else ""
    return heading + ("Ubuntu 26.04 LTS x64 可安装 .deb，或按 ZIP 内的 INSTALL.txt 安装依赖。"
             "Arch Linux x86_64 使用 pacman -U 安装 .pkg.tar.zst。"
             "Fedora 44 选 fc44 RPM，Rocky Linux 10 启用 CRB 和 EPEL 后选 el10 RPM，用 dnf 安装。"
             "Windows x64 请解压 ZIP 后运行 zml.exe。系统安装请使用包管理器更新。"
             "本包不含游戏、Java 运行时、账户或源码。校验值见 SHA256SUMS。\n\n"
             f"对应源码及构建脚本（GPLv3）：https://github.com/{REPOSITORY}/tree/{commit}\n"
             f"Windows 静态依赖的准确源码 URL 和 SHA-256："
             f"https://github.com/{REPOSITORY}/blob/{commit}/cmake/windows-dependencies.json")


def publish(tag, commit, directory, *, source_archive):
    version = tag[1:]
    seal(directory, version, commit, verify=True, source_archive=source_archive)
    preflight(tag, commit)
    notes = release_notes(tag, commit)
    title = f"ZML {tag}"
    heading, _, rest = notes.partition("\n")
    if heading.startswith(f"# {title} "):
        title = heading.removeprefix("# ").strip()
        notes = rest.lstrip()
    subprocess.run(["gh", "release", "create", tag, "--repo", REPOSITORY, "--verify-tag", "--draft",
                    "--title", title, "--notes", notes, *sorted(directory.iterdir())], check=True)
    draft = preflight(tag, commit, expect_draft=True)
    verify_assets(directory, draft["assets"])
    result = api(f"releases/{draft['id']}", "--method", "PATCH", "-F", "draft=false", "-f", "make_latest=true")
    base = f"https://github.com/{REPOSITORY}/releases/"
    check(result["tag_name"] == tag and not result["draft"] and not result["prerelease"]
          and result["html_url"] == base + "tag/" + tag, "Unexpected published release metadata")
    verify_assets(directory, result["assets"])
    for asset in result["assets"]:
        check(asset["browser_download_url"] == base + f"download/{tag}/{asset['name']}", "Unexpected asset URL")
    print(result["html_url"])


if __name__ == "__main__":
    tag, commit = release_identity(os.environ, json.loads(Path(os.environ["GITHUB_EVENT_PATH"]).read_text()))
    if sys.argv[1:] == ["check"]:
        preflight(tag, commit)
        with Path(os.environ["GITHUB_OUTPUT"]).open("a") as output:
            print(f"version={tag[1:]}", file=output)
    elif sys.argv[1:] == ["publish"]:
        publish(tag, commit, Path("release"), source_archive=Path("source-check/zml-source.tar.gz"))
    else:
        sys.exit("Expected check or publish")
