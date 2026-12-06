#!/usr/bin/env python3
"""Generate concise, source-grounded Stable and Nightly GitHub release notes."""

import argparse
import re
import subprocess
from pathlib import Path

DEVICE_LABELS = {
    "x3-x4": "X3 / X4",
    "sticky": "Seeed reTerminal Sticky",
    "x4pro": "X4 Pro",
    "x4c": "X4 Classic",
    "papermono": "Paper Mono",
    "metalio-eink4": "MetalIO EInk4",
    "eego-a4": "EEGO A4",
    "picco": "BOOX Picco",
}
COMMIT_GROUPS = {
    "feat": "✨ New Features",
    "fix": "🐛 Bug Fixes",
    "bugfix": "🐛 Bug Fixes",
    "perf": "⚡ Performance Improvements",
    "refactor": "🔧 Code Improvements",
    "docs": "📚 Documentation",
    "build": "🏗️ Build & Infrastructure",
    "ci": "🏗️ Build & Infrastructure",
    "test": "🧪 Testing",
    "chore": "🛠️ Maintenance",
}
GROUPS = (*dict.fromkeys(COMMIT_GROUPS.values()), "Other Changes")
MAX_ENTRIES = 60
STABLE_VERSION = re.compile(r"([0-9]+)\.([0-9]+)\.([0-9]+)-r([1-9][0-9]*)")


def git(*args):
    result = subprocess.run(["git", *args], encoding="utf-8", capture_output=True, check=True)
    return result.stdout.strip()


def ancestor(ref, source):
    try:
        return subprocess.run(["git", "merge-base", "--is-ancestor", ref, source],
                              capture_output=True, check=False).returncode == 0
    except OSError:
        return False


def previous_stable(version, source):
    match = STABLE_VERSION.fullmatch(version)
    if not match:
        return ""
    current = tuple(map(int, match.groups()))
    candidates = []
    for tag in git("tag", "--list", "razor-crest-v*").splitlines():
        found = STABLE_VERSION.fullmatch(tag.removeprefix("razor-crest-v"))
        if not found or not tag.startswith("razor-crest-v"):
            continue
        candidate = tuple(map(int, found.groups()))
        if candidate < current:
            candidates.append((candidate, tag))
    for _, tag in sorted(candidates, reverse=True):
        if ancestor(tag, source):
            return tag
    return ""


def changes(previous, source, repo, max_entries=MAX_ENTRIES):
    if not previous or not ancestor(previous, source):
        return "No prior comparable release source revision is available."
    rows = git("log", "--no-merges", "--format=%h%x09%s",
               f"{previous}..{source}").splitlines()
    if not rows:
        return "No non-merge commits since the previous release."
    groups = {name: [] for name in GROUPS}
    for line in rows:
        sha, sep, subject = line.partition("\t")
        if not sep:
            continue
        subject = subject.replace("|", "/").replace("`", "'").strip()
        prefix = re.match(r"^([a-z]+)(?:\([^)]*\))?!?:", subject, re.IGNORECASE)
        group = COMMIT_GROUPS.get(prefix.group(1).lower() if prefix else "", "Other Changes")
        groups[group].append(f"- {subject} ([{sha}](https://github.com/{repo}/commit/{sha}))")
    lines = [f"Comparison baseline: `{previous}` — {len(rows)} non-merge commits.", ""]
    count = 0
    for group in GROUPS:
        selected = groups[group] if max_entries is None else groups[group][:max(0, max_entries - count)]
        if selected:
            lines += [f"**{group}**", "", *selected, ""]
            count += len(selected)
    if len(rows) > count:
        lines.append(f"_And {len(rows) - count} additional commits; see the compare link below._")
    lines.append(f"[View full changes](https://github.com/{repo}/compare/{previous}...{source})")
    return "\n".join(lines)


def build_notes(channel, version, tag, source, repo, base, firmware_files,
                previous="", notice=""):
    labels = dict(DEVICE_LABELS)
    if channel == "nightly":
        labels["metalio-eink4-plus"] = "Metalio E-Ink 4 Plus"
    expected = {f"razor-crest-{version}-{device}.bin" for device in labels}
    assets = {path.name: path for path in firmware_files}
    if assets.keys() != expected:
        raise ValueError(f"Expected {len(expected)} matching firmware images: missing={expected - assets.keys()}, "
                         f"extra={assets.keys() - expected}")
    if channel == "stable":
        previous = previous or previous_stable(version, source)
    elif channel != "nightly":
        raise ValueError(f"Unrecognized channel: {channel}")
    if previous and not ancestor(previous, source):
        previous = ""
    lines = [
        f"Razor-Crest {'Nightly' if channel == 'nightly' else 'Stable'} firmware based on CrossPoint {base}.",
        "",
        f"**Version:** `{version}`  ",
        f"**Source commit:** [`{source[:7]}`](https://github.com/{repo}/commit/{source})  ",
        "**Channel:** " + ("Nightly (development build; not a stable release)" if channel == "nightly"
                           else "Stable"),
        "",
    ]
    if notice:
        lines += [f"**Release update:** {notice}", ""]
    lines += ["### Firmware downloads", "",
              "| Device | Firmware asset | Size |", "| --- | --- | ---: |"]
    for device, label in labels.items():
        filename = f"razor-crest-{version}-{device}.bin"
        size = assets[filename].stat().st_size / (1024 * 1024)
        lines.append(f"| {label} | `{filename}` | {size:.2f} MiB |")
    lines += ["",
              "Choose only the image built for your device. BOOX Picco uses USB app-only "
              "installation and does not support on-device OTA/SD firmware updates. "
              "OnePage Reader is CrossPoint-only due to its application partition limit.",
              "",
              "### Changes since " + ("previous Stable" if channel == "stable" else "previous Nightly"),
              "",
              changes(previous, source, repo, max_entries=None if channel == "stable" else MAX_ENTRIES),
              "",
              "SHA256SUMS.txt contains checksums for the firmware assets. "
              + ("release-manifest.json documents the Stable release."
                 if channel == "stable" else "latest-nightly.json documents the Nightly release."),
              ""]
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--channel", choices=["stable", "nightly"], required=True)
    parser.add_argument("--version", required=True)
    parser.add_argument("--tag", required=True)
    parser.add_argument("--source", required=True)
    parser.add_argument("--repository", required=True)
    parser.add_argument("--base-version", required=True)
    parser.add_argument("--dist", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--previous", default="")
    parser.add_argument("--notice", default="")
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+", args.repository):
        parser.error("Invalid GitHub repository")
    if not re.fullmatch(r"[0-9a-f]{40}", args.source):
        parser.error("Source must be a full commit SHA")
    if args.tag != (f"razor-crest-v{args.version}" if args.channel == "stable"
                    else f"rn-v{args.version}"):
        parser.error("Release tag/version mismatch")
    args.output.write_text(build_notes(args.channel, args.version, args.tag, args.source,
                                       args.repository, args.base_version,
                                       list(args.dist.glob("razor-crest-*.bin")),
                                       args.previous, args.notice), encoding="utf-8")


if __name__ == "__main__":
    main()
