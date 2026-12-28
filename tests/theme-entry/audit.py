"""Audit shipped package contents and foreground/background pairs without network access."""

import json
from pathlib import Path
import re
import zipfile


ROOT = Path(__file__).resolve().parents[2]
ROLES = set(re.findall(r"\bX\((\w+)\)", (ROOT / "include/Gui/ThemeColors.hpp").read_text()))
TEXT = {
    "ink": ["canvas", "input", "surface", "chatAssistant", "chatUser", "chatNotice", "instanceHover"],
    "secondary": ["canvas", "input", "surface"],
    "accentText": ["canvas", "surface", "tint"],
    "link": ["canvas"],
    "linkVisited": ["surface"],
    "chatSpeaker": ["chatUser", "chatAssistant"],
    "graphLabel": ["surface"],
    "placeholder": ["input"],
    "onAccent": ["accent", "accentHover", "accentPressed"],
    "onDanger": ["danger", "dangerHover", "dangerPressed"],
    "disabledInk": ["buttonDisabled", "canvas", "input", "subtle", "surface"],
    "buttonText": ["button", "buttonHover", "buttonPressed", "buttonChecked"],
    "warningText": ["warningTint", "surface"],
    "dangerText": ["dangerTint", "surface", "canvas"],
    "successText": ["successTint", "surface"],
    "progressText": ["progressTrack", "progressFill"],
    "selectionText": ["selection", "instanceSelected"],
    "highlightedText": ["highlight"],
    "downloadStatusText": ["downloadStatus"],
    "badgeText": ["badge"],
    "menuText": ["menu"],
    "menuSelectionText": ["menuSelection"],
    "tooltipText": ["tooltip"],
    "logMatchText": ["logMatch"],
}
for role in ROLES:
    if role.startswith(("ansi", "log")) and role not in {"logMatch", "logMatchText"}:
        TEXT[role] = ["input"]
GRAPHICS = {
    "icon": ["surface", "input", "instanceHover", "button", "buttonHover", "buttonPressed"],
    "iconSelected": ["selection", "tint", "input", "instanceHover", "instanceSelected"],
    "iconDisabled": ["buttonDisabled"],
    "focus": ["surface", "input"],
    "scrollHandle": ["surface"],
    "switchThumb": ["switchOff", "accent"],
}


def luminance(color):
    def channel(value):
        value /= 255
        return value / 12.92 if value <= 0.04045 else ((value + 0.055) / 1.055) ** 2.4

    r, g, b = map(channel, bytes.fromhex(color[1:]))
    return r * 0.2126 + g * 0.7152 + b * 0.0722


def check_pairs(colors, pairs, minimum):
    ratios = []
    for foreground, backgrounds in pairs.items():
        for background in backgrounds:
            a, b = sorted(map(luminance, (colors[foreground], colors[background])))
            ratio = (b + 0.05) / (a + 0.05)
            if ratio < minimum:
                raise ValueError(f"{foreground} on {background} has contrast {ratio:.2f}")
            ratios.append(ratio)
    return min(ratios)


def audit(folder):
    names = {"theme.qss", "theme.json", "logo.png"}
    if {p.name for p in folder.iterdir()} != names:
        raise ValueError(f"Unexpected files in {folder.name}")
    with zipfile.ZipFile(ROOT / "docs/themes" / (folder.name + ".zip")) as archive:
        if sorted(archive.namelist()) != sorted(names):
            raise ValueError(f"Unexpected archive entries for {folder.name}")
        for name in names:
            if archive.read(name) != (folder / name).read_bytes():
                raise ValueError(f"Archive mismatch for {folder.name}/{name}")
    data = json.loads((folder / "theme.json").read_text(encoding="utf-8"))
    if data["formatVersion"] != 2 or data["id"] != folder.name:
        raise ValueError(f"Unexpected version or ID for {folder.name}")
    colors = data["colors"]
    if colors.pop("version") != 1 or colors.keys() != ROLES:
        raise ValueError(f"Incomplete colors for {folder.name}")
    if any(not re.fullmatch("#[a-fA-F0-9]{6}", rgb) for rgb in colors.values()):
        raise ValueError(f"Unexpected RGB value for {folder.name}")
    qss = (folder / "theme.qss").read_text(encoding="utf-8")
    if re.search(r"#[a-fA-F0-9]{6}\b|\b(?:rgba?|palette)\(", qss):
        raise ValueError(f"Color outside the manifest for {folder.name}")
    if not set(re.findall(r"theme\((\w+)\)", qss)) <= ROLES:
        raise ValueError(f"Unregistered role in {folder.name}")
    if re.search(r"padding(?:-\w+)?\s*:\s*-\d|border-(?:left|right)\s*:\s*\d{2,}px", qss):
        raise ValueError(f"Decoration or content obscured by box geometry in {folder.name}")
    text = check_pairs(colors, TEXT, 4.5)
    icons = check_pairs(colors, GRAPHICS, 3.0)
    print(f"{folder.name}  {len(colors)} colors  text ≥ {text:.2f}  icons ≥ {icons:.2f}")


if __name__ == "__main__":
    for package in sorted((ROOT / "assets/themes").iterdir()):
        if package.is_dir():
            audit(package)
