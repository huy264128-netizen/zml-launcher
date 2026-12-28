"""Run one frozen theme-entry binary and collect synthetic, per-theme evidence.

The production binary is fingerprinted separately and never included in ZIPs.
The only image sources are named captures in this run's fresh temporary tree.
"""

import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import zipfile


ROOT = Path(__file__).resolve().parents[2]
VIEWS = {
    "home": "首页，根节点选中，实例图标、占位文字、警告、错误与 ANSI 日志",
    "tree": "首页，鼠标选中首个实例后按向下键，焦点留在实例树",
    "menu": "从真实实例树打开的菜单，独立弹出层原图，未触发操作",
    "downloads": "下载中心，无下载任务，检查禁用操作与筛选栏",
    "resources": "资源下载，选中合成实例，未执行搜索",
    "rows": "同一资源页的真实列表委托，使用合成条目，选中行、版本标记与警告",
    "chat": "助手，空会话与输入框",
    "messages": "助手，通过会话列表打开本地合成问答",
    "tools": "助手，实际消息控件展示成功、失败和进行中三种合成状态",
    "settings": "常规设置与主题入口",
    "center": "主题中心，当前主题已生效，应用按钮禁用",
    "narrow-center": "从常规设置进入主题中心，720 × 480 逻辑像素",
    "hover": "主题中心，返回按钮悬停",
    "pressed": "主题中心，返回按钮按下",
    "preview": "应用前，只有预览子树显示候选主题，目录仍然显示上一主题",
    "restored": "恢复默认后的真实首页，使用当前模拟系统调色板",
}
CORE = [key for key in VIEWS if key not in {"narrow-center", "hover", "pressed", "preview", "restored"}]
ENGLISH = ["home", "tree", "rows", "tools", "settings", "center"]


def digest(data):
    return hashlib.sha256(data).hexdigest()


def fingerprint(path):
    before = path.stat()
    value = digest(path.read_bytes())
    current = path.stat()
    if before.st_mtime_ns != current.st_mtime_ns or before.st_size != current.st_size:
        raise RuntimeError("Build changed during verification")
    return {
        "sha256": value, "size": current.st_size, "mtime_ns": current.st_mtime_ns,
        "mtime_utc": datetime.fromtimestamp(current.st_mtime, timezone.utc).isoformat(),
    }


def encode(data):
    return (json.dumps(data, ensure_ascii=False, indent=2) + "\n").encode("utf-8")


def review_pack(folder, screens, build, theme_id, title):
    default = theme_id == "default"
    entries = {}
    index = []
    views = CORE if default else list(VIEWS)
    for language, scale in [("zh_CN", "1"), ("zh_CN", "1.25"), ("zh_CN", "2"), ("en", "1")]:
        dpr = float(scale)
        for system in ["dark", "light"]:
            selected = ENGLISH if language == "en" else views
            for view in selected:
                source = screens / f"{language}-{scale}" / f"{system}-{theme_id}-{view}.png"
                if source.is_symlink() or not source.resolve().is_relative_to(screens):
                    raise ValueError("Expected a local screenshot")
                data = source.read_bytes()
                width, height = struct.unpack(">II", data[16:24])
                size = (720, 480) if view == "narrow-center" else (1200, 800)
                valid_size = (width, height) == tuple(int(dpr * s) for s in size)
                if view == "menu":
                    valid_size = 32 * dpr < width < 1200 * dpr and 24 * dpr < height < 800 * dpr
                if not data.startswith(b"\x89PNG\r\n\x1a\n") or not valid_size:
                    raise ValueError(f"Unexpected capture size for {source.name}")
                name = f"{language}/{round(100 * dpr)}/{system}/{view}.png"
                entries[name] = data
                index.append({"path": name, "view": view, "system": system, "scale": dpr,
                              "language": language, "width": width, "height": height,
                              "sha256": digest(data)})
    entries["index.json"] = encode({"theme": theme_id, "title": title, "build": build,
                                     "descriptions": {k: VIEWS[k] for k in views}, "images": index})
    lines = [
        f"# {title} · ZML 整页复核", "",
        f"共 {len(index)} 张 Qt 主窗口和实例菜单原始截图。请先打开 zh_CN/100/dark 下的 home、tree、rows、center、tools，"
        "再对照 light、125% 和 200% 的相同页面。英文样本在 en/100 下。", "",
        "## 构建与范围", "",
        f"- 截图用的真实应用测试入口 SHA256 为 `{build['capture']['sha256']}`。",
        f"- 该文件的 UTC 修改时间为 `{build['capture']['mtime_utc']}`。",
        f"- 对应本机常规程序 SHA256 为 `{build['application']['sha256']}`。",
        f"- 常规程序的 UTC 修改时间为 `{build['application']['mtime_utc']}`。",
        "- 整套截图共用同一个测试可执行文件，链接启动器的 main()、真实主窗和各业务页。"
        "测试目标增加 Qt Test 回调和内存钥匙串，常规程序不包含回调。",
        "- 使用 Linux Qt offscreen、合成临时目录、六个示例实例和本地测试会话。"
        "每个语言和缩放组合使用独立的临时目录，各主题在同一组合内复用该目录并逐次重启。",
        "- dark 和 light 是测试用 Qt 系统调色板。截图不包含桌面合成器、操作系统原生窗口装饰或真实账户。"
        "没有启动游戏、访问网络、执行助手工具或发送问答。",
        "- index.json 列出每张图的尺寸、页面含义和 SHA256。SHA256SUMS 可用于校验解压后的文件。",
        "", "## 页面索引", "",
    ]
    lines += [f"- `{key}.png`  {VIEWS[key]}" for key in views]
    entries["REVIEW.md"] = ("\n".join(lines) + "\n").encode("utf-8")
    entries["SHA256SUMS"] = "".join(f"{digest(data)}  {path}\n"
                                     for path, data in entries.items()).encode("ascii")
    filename = folder / f"ZML-review-{theme_id}-{build['capture']['sha256'][:12]}.zip"
    with zipfile.ZipFile(filename, "x") as z:
        for name, data in entries.items():
            dest = zipfile.ZipInfo(name)
            dest.external_attr = 0o100644 << 16
            z.writestr(dest, data, compress_type=zipfile.ZIP_STORED if name.endswith(".png")
                       else zipfile.ZIP_DEFLATED)
    with zipfile.ZipFile(filename) as z:
        if sorted(z.namelist()) != sorted(entries) or any(z.read(k) != v for k, v in entries.items()):
            raise ValueError(f"Failed to verify {filename.name}")
    return {"id": theme_id, "images": len(index), "archive": filename.name, **fingerprint(filename)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", type=Path, required=True)
    parser.add_argument("--entry-build", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    screens = out / "screens"
    entry = args.entry_build / "launcher/theme_entry_test"

    def binaries():
        return {"application": fingerprint(args.app), "capture": fingerprint(entry)}

    build = binaries()
    (out / "build.json").write_bytes(encode(build))
    print(json.dumps(build), flush=True)
    with (out / "entry.log").open("w") as log:
        subprocess.run(["ctest", "--test-dir", args.entry_build, "-j1", "--output-on-failure",
                        "-R", r"^theme_(entry_(zh_CN|en)_(1|1\.25|2)|palette_contract)$"],
                       env={**os.environ, "ZML_THEME_SCREENSHOTS": str(screens)},
                       stdout=log, stderr=subprocess.STDOUT, check=True)
    if binaries() != build:
        raise RuntimeError("The application or test binary changed during the capture")
    themes = {"default": "默认主题"}
    for path in sorted((ROOT / "assets/themes").glob("zml.*/theme.json")):
        meta = json.loads(path.read_text(encoding="utf-8"))
        if path.parent.name != meta["id"]:
            raise ValueError("Unexpected packaged theme")
        themes[path.parent.name] = meta["nameZh"] + " · " + meta["name"]
    results = []
    packets = out / "packets"
    packets.mkdir()
    for theme, title in themes.items():
        info = review_pack(packets, screens, build, theme, title)
        print(info["archive"], info["images"], info["sha256"], flush=True)
        results.append(info)
    (out / "index.json").write_bytes(encode({"build": build, "packages": results}))


if __name__ == "__main__":
    main()
