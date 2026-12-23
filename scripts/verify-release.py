#!/usr/bin/env python3
"""Check the public tree or verify downloaded release assets on a macOS runner."""
import argparse
import hashlib
from pathlib import Path
import plistlib
import re
import subprocess
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
LEGAL = (
    "LICENSE", "THIRD_PARTY_NOTICES.md", "licenses/SQLite-Public-Domain.txt",
    "licenses/LGPL-3.0-NOTICE.txt", "licenses/LGPL-3.0.txt", "licenses/GPL-3.0.txt",
    "licenses/MSVC-Runtime-Notices.txt", "licenses/Qt-Third-Party.txt",
    "licenses/Unicode-3.0.txt", "licenses/jieba-MIT.txt",
    "licenses/pinyin-data-MIT.txt", "licenses/phrase-pinyin-data-MIT.txt",
)
WEB_LICENSES = (
    "LICENSE",
    "licenses/Unicode-3.0.txt",
    "licenses/jieba-MIT.txt",
    "licenses/pinyin-data-MIT.txt",
    "licenses/phrase-pinyin-data-MIT.txt",
)
PRIVATE = {
    "email": re.compile(r"[\w.+%-]{1,64}@[a-z0-9.-]+\.[a-z]{2,}\b", re.I | re.ASCII),
    "student ID": re.compile(r"(?<!\d)20[0-3]\d{7,10}(?!\d)|(?:学号|student[ _-]*id)\D{0,10}\d{6,16}", re.I),
    "home directory": re.compile(r"(?:[/]Users/|[A-Za-z]:[\\/]Users[\\/])[^/\\\s]+[/\\]", re.I),
}
CORE = re.compile(r"\bQString\w*|#\s*include\s*[<\"](?:[^>\"]*/)?(?:Q[A-Za-z]|q[a-z])|[\u3400-\u9fff\uf900-\ufaff\U00020000-\U000323af]")


def require(condition, message):
    if not condition:
        raise SystemExit(f"Verification failed: {message}")


def check_text(name, text):
    for kind, pattern in PRIVATE.items():
        hit = pattern.search(text)
        if hit:
            line = text.count("\n", 0, hit.start()) + 1
            require(False, f"possible {kind} in {name}, line {line}")


def check_repo(check_core):
    subprocess.run(["node", "scripts/generate-code-packs.mjs", "--check"], cwd=ROOT, check=True)
    subprocess.run(["node", "scripts/generate-affixes.mjs", "--check"], cwd=ROOT, check=True)
    # Include new files in local reviews as well as tracked files in ignored directories.
    names = subprocess.check_output(
        ["git", "ls-files", "-z", "--cached", "--others", "--exclude-standard"], cwd=ROOT
    ).decode("utf-8").split("\0")
    sizes = {}
    count = 0
    for name in filter(None, names):
        path = ROOT / name
        if not path.exists() and not path.is_symlink():  # unstaged removal
            continue
        check_text("source path", name)
        parts = Path(name).parts
        require(not any(p.lower() in {"reference", "presentation", "course", "coursework", "课程", "课程作业"}
                        for p in parts[:-1]), f"course material in {name}")
        require(not path.is_symlink() and path.is_file(), f"unexpected source entry {name}")
        sizes[parts[0]] = sizes.get(parts[0], 0) + path.stat().st_size
        require(sizes[parts[0]] < 90 * 1024**2, f"oversized source tree under {parts[0]}")
        require(not re.search(r"\.sqlite3(?:-wal|-shm)?$|weakkey-backup.*\.json$", name, re.I),
                f"private data file {name}")
        data = path.read_bytes()
        count += 1
        if path.suffix.lower() in {".png", ".ico", ".icns"}:
            continue
        text = data.decode("utf-8", errors="replace")
        if name == "third_party/sqlite3/sqlite3.c":
            # Upstream uses numeric cross-reference tags and a two-billion limit.
            text = text.replace("/Users" + "/me/foo.db", "")
            text = re.sub(r"tag-\d{10,12}\b|(?<!\d)20{9}(?:00)?(?!\d)", "", text)
        check_text(name, text)
        if check_core and name.startswith(("src/core/", "src/storage/")):
            hit = CORE.search(text)
            if hit:
                line = text.count("\n", 0, hit.start()) + 1
                require(False, f"Qt reference or Han character in {name}, line {line}")
    for name in LEGAL:
        require((ROOT / name).is_file() and (ROOT / name).stat().st_size, f"missing {name}")
    print(f"Public tree checked ({count} files)" + (", including core/storage boundaries" if check_core else ""))


def digest(path):
    result = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            result.update(chunk)
    return f"{result.hexdigest()}  {path.name}\n"


def prepare_web(version):
    dist = ROOT / "web/dist"
    offline = dist / f"WeakKey-{version}-web-offline.html"
    notices = [(name, (ROOT / name).read_bytes()) for name in WEB_LICENSES]
    for path in (dist / "index.html", offline):
        html = path.read_bytes()
        for name, notice in notices:
            if notice not in html:
                html += b"\n<!-- " + name.encode("ascii") + b"\n" + notice + b"\n-->\n"
        require(len(html) <= 1_300_000, f"offline HTML with licenses exceeds budget: {len(html)} B")
        path.write_bytes(html)
    offline.with_suffix(".html.sha256").write_text(digest(offline), encoding="ascii")


def check_windows(path, version):
    with zipfile.ZipFile(path) as archive:
        entries = {n.replace("\\", "/"): n for n in archive.namelist()}
        require(len(entries) == len(archive.infolist()), "duplicate ZIP paths")
        forbidden = {"qt6network.dll", "tls", "networkinformation", "generic", "vc_redist.x64.exe",
                     "opengl32sw.dll", "d3dcompiler_47.dll", "dxcompiler.dll", "dxil.dll"}
        for name in entries:
            check_text("ZIP path", name)
            require(not set(name.lower().split("/")) & forbidden,
                    f"unexpected Windows dependency {name}")
        for name in ("WeakKey.exe", "platforms/qwindows.dll", "Qt6Widgets.dll", "Qt6Core.dll",
                     "Qt6Gui.dll", "README-Windows.txt", "VERSION.txt", *LEGAL):
            require(name in entries and archive.getinfo(entries[name]).file_size, f"missing ZIP entry {name}")
        for name in LEGAL:
            # Windows checkouts may translate LF to CRLF.
            notice = archive.read(entries[name]).replace(b"\r\n", b"\n")
            require(notice == (ROOT / name).read_bytes().replace(b"\r\n", b"\n"), f"ZIP notice mismatch: {name}")
        info = archive.read(entries["VERSION.txt"]).decode("utf-8-sig")
        require(info.splitlines()[0] == f"WeakKey {version}", "ZIP version mismatch")
        check_text("README-Windows.txt", archive.read(entries["README-Windows.txt"]).decode("utf-8-sig"))
        require(archive.testzip() is None, "corrupt ZIP")


def check_macos(path, version):
    with tempfile.TemporaryDirectory() as directory:
        subprocess.run(["hdiutil", "attach", "-readonly", "-nobrowse", "-mountpoint", directory, path], check=True)
        try:
            bundle = Path(directory) / "WeakKey.app"
            subprocess.run(["codesign", "--verify", "--deep", "--strict", bundle], check=True)
            contents = bundle / "Contents"
            info = plistlib.loads((contents / "Info.plist").read_bytes())
            require(info.get("CFBundleShortVersionString") == version, "DMG version mismatch")
            for name in LEGAL:
                entry = contents / "Resources/legal" / name
                require(entry.read_bytes() == (ROOT / name).read_bytes(), f"DMG notice mismatch: {name}")
        finally:
            subprocess.run(["hdiutil", "detach", directory], check=True)


def check_assets(directory, version):
    dmg, windows, web = paths = [directory / f"WeakKey-{version}-{suffix}" for suffix in
                                ("macos-arm64.dmg", "windows-x64.zip", "web-offline.html")]
    sums = directory / "SHA256SUMS.txt"
    expected = {file for path in paths for file in (path, Path(str(path) + ".sha256"))}
    require(set(directory.iterdir()) - {sums} == expected, "expected exactly three versioned assets and their .sha256 files")
    lines = []
    for path in paths:
        require(path.is_file() and path.stat().st_size, f"empty or missing {path.name}")
        line = digest(path)
        require(Path(str(path) + ".sha256").read_text(encoding="ascii") == line, f"SHA-256 mismatch: {path.name}")
        lines.append(line)
    html = web.read_text(encoding="utf-8")
    check_text(web.name, html)
    require(re.search(r'window\.__WEAKKEY_VERSION__\s*=\s*"' + re.escape(version) + r'"\s*;', html),
            "offline HTML version mismatch")
    for name in WEB_LICENSES:
        require((ROOT / name).read_text(encoding="utf-8") in html, f"missing offline HTML license: {name}")
    check_windows(windows, version)
    check_macos(dmg, version)
    sums.write_text("".join(lines), encoding="ascii")
    print("".join(lines), end="")


def release_notes(version):
    text = (ROOT / "CHANGELOG.md").read_text(encoding="utf-8")
    section = re.search(rf"^## {re.escape(version)}\n+(.*?)(?=^## |\Z)", text, re.M | re.S)
    require(section and section[1].strip(), f"CHANGELOG.md has no notes for {version}")
    return section[1].strip()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check-repo", action="store_true", help="scan the public repository")
    parser.add_argument("--check-core", action="store_true", help="also enforce the Qt-free C++ boundary")
    parser.add_argument("--prepare-web", action="store_true", help="add MIT notice and offline checksum after build-web")
    parser.add_argument("--tag", help="require an exact vMAJOR.MINOR.PATCH tag")
    parser.add_argument("--artifacts", type=Path, help="verify the flat release download directory on macOS")
    parser.add_argument("--notes", action="store_true", help="print the changelog section of VERSION and exit")
    args = parser.parse_args()
    if not any(vars(args).values()):
        parser.error("specify --check-repo or a verification mode")
    version = (ROOT / "VERSION").read_text(encoding="utf-8").strip()
    require(re.fullmatch(r"(?:0|[1-9][0-9]*)(?:\.(?:0|[1-9][0-9]*)){2}", version), "invalid VERSION")
    if args.tag is not None:
        require(args.tag == "v" + version, "tag does not match VERSION")
    notes = release_notes(version)
    if args.notes:
        print(notes)
        return
    print(f"WeakKey {version}")
    check_repo(args.check_core)
    if args.prepare_web:
        prepare_web(version)
    if args.artifacts:
        check_assets(args.artifacts.resolve(), version)


if __name__ == "__main__":
    main()
