#!/usr/bin/env python3
"""Prepare a stable build, package verified assets, then advertise a published release."""

import argparse
import datetime as dt
import hashlib
import html
import importlib.util
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile
from dataclasses import dataclass

ROOT = Path(__file__).resolve().parents[2]
HINTS = "resources/startupHints/index.html"
REPO = "https://github.com/cheyuze/OpenBoard-Cheyuze"
SITE = "https://xiwang.cheyuze.top/openboard"
MIRRORS = ("https://ghproxy.net/", "https://gh-proxy.com/", "https://gh-proxy.org/")
START = "<!-- openboard-release:start -->"
END = "<!-- openboard-release:end -->"
CHINA = dt.timezone(dt.timedelta(hours=8))

# Share the receiver's size, channel, checksum and compatibility checks.
spec = importlib.util.spec_from_file_location("receiver", Path(__file__).with_name("receive-release.py"))
receiver = importlib.util.module_from_spec(spec)
spec.loader.exec_module(receiver)


def require(condition, message):
    if not condition:
        raise ValueError(message)


def numbers(version):
    require(isinstance(version, str) and receiver.VERSION.fullmatch(version), "Expected a stable X.Y.Z version")
    parts = tuple(map(int, version.split(".")))
    require(".".join(map(str, parts)) == version, "Do not pad version components with zeroes")
    return parts


def text(name):
    return (ROOT / name).read_text(encoding="utf-8")


def replace_one(pattern, replacement, content):
    result, count = re.subn(pattern, replacement, content, flags=re.MULTILINE)
    require(count == 1, f"Expected exactly one match for {pattern}")
    return result


def put(name, value):
    path = ROOT / name
    old = path.read_bytes() if path.exists() else b""
    if isinstance(value, str):
        value = value.replace("\n", "\r\n" if b"\r\n" in old else "\n").encode("utf-8")
    if old != value:
        receiver.atomic_write(path, value)


def json_bytes(obj):
    return (json.dumps(obj, indent=2, ensure_ascii=False) + "\n").encode("utf-8")


def build_version(content):
    fields = {}
    for key in ("MAJ", "MIN", "PATCH", "TYPE"):
        found = re.findall(rf"^VERSION_{key}[ \t]*=[ \t]*([^#\s]+)[ \t]*(?:#.*)?$", content, re.M)
        require(len(found) == 1, f"Missing or duplicate VERSION_{key}")
        fields[key] = found[0]
    require(fields["TYPE"] == "r", "Only VERSION_TYPE=r can be published")
    result = ".".join(fields[k] for k in ("MAJ", "MIN", "PATCH"))
    numbers(result)
    return result


def plain(line):
    line = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", line)
    return re.sub(r"\*\*|[\x60]", "", line).strip()


@dataclass(frozen=True)
class Notes:
    title: str
    summary: str
    items: list


def notes_for(content, version):
    section = re.split(r"^---[ \t]*$|(?=^# )", content.strip(), flags=re.M)
    head = next((s.strip() for s in section if s.strip()), "")
    lines = [s.strip() for s in head.splitlines() if s.strip()]
    require(len(lines) >= 3 and lines[0] == f"# OpenBoard 车厘子定制版 {version}",
            "The first RELEASE_NOTES.md entry must match the build version")
    require(lines[1].startswith("## "), "Add a release headline under the version heading")
    title = plain(lines[1][3:])
    items = [plain(s[2:]) for s in lines[2:] if s.startswith("- ")]
    require(title and 1 <= len(items) <= 28 and all(items), "Add a title and 1 to 28 release bullets")
    summary = plain(lines[2]) if not lines[2].startswith("- ") else items[0]
    require(summary and len(title) <= 80 and len(summary) <= 300, "Use a concise release headline and summary")
    return Notes(title, summary, items)


def hints(content, version, title, intro=None):
    replacements = [
        (r"(<title>)[^<]*(</title>)", f"OpenBoard {version} · {title}"),
        (r'(<strong class="version">)[^<]*(</strong>)', version),
        (r"(<h1>)[^<]*(</h1>)", title),
    ]
    if intro:
        replacements.append((r'(<p class="intro">)[^<]*(</p>)', intro))
    for pattern, value in replacements:
        content = replace_one(pattern, lambda m: m[1] + html.escape(value, quote=False) + m[2], content)
    return content


def published():
    return json.loads(text("update.json"))


def check_build(version):
    numbers(version)
    require(build_version(text("version.txt")) == version, "Unexpected version.txt")
    require(json.loads(text("vcpkg.json"))["version-string"] == version, "Stale vcpkg.json")
    notes = notes_for(text("RELEASE_NOTES.md"), version)
    content = text(HINTS)
    intro = notes.summary if version != published()["version"] else None
    require(content == hints(content, version, notes.title, intro), "Stale startup page. Run prepare first")
    return notes


def prepare(version):
    """Change build inputs only. Leave both live download pointers untouched."""
    numbers(version)
    previous = published()["version"]
    require(numbers(version) >= numbers(previous), "Refusing a downgrade")
    if version == previous:
        check_build(version)
        return
    log = text("RELEASE_NOTES.md")
    draft = "# OpenBoard 车厘子定制版 未发布"
    heading = f"# OpenBoard 车厘子定制版 {version}"
    if log.startswith(draft + "\n"):
        log = heading + log[len(draft):]
    notes = notes_for(log, version)
    require(log.splitlines().count(heading) == 1, "Duplicate release heading")
    require(f"# OpenBoard 车厘子定制版 {previous}" in log.splitlines(),
            "Add a new entry above the previous release. Keep its history intact")
    config = text("version.txt")
    for key, value in zip(("MAJ", "MIN", "PATCH", "TYPE"), [*version.split("."), "r"]):
        config = replace_one(rf"^(VERSION_{key}[ \t]*=[ \t]*)[^#\s]+", lambda m: m[1] + value, config)
    require(build_version(config) == version, "Failed to set build version")
    vcpkg = replace_one(r'("version-string"\s*:\s*")[^"]+"', lambda m: m[1] + version + '"', text("vcpkg.json"))
    require(json.loads(vcpkg)["version-string"] == version, "Invalid vcpkg version")
    page = hints(text(HINTS), version, notes.title, notes.summary)
    for name, data in (("version.txt", config), ("RELEASE_NOTES.md", log), ("vcpkg.json", vcpkg), (HINTS, page)):
        put(name, data)
    check_build(version)


def locations(version):
    name = f"OpenBoard-cheyuze-{version}-x64.exe"
    source = f"OpenBoard-cheyuze-{version}-source.zip"
    download = f"{REPO}/releases/download/v{version}"
    github = f"{download}/{name}"
    website = f"{SITE}/releases/{version}/{name}"
    return dict(version=version, websiteUrl=website, githubUrl=github,
                urls=[website, github, *(prefix + github for prefix in MIRRORS)], url=github,
                sourceUrl=f"{REPO}/tree/v{version}", sourceArchiveName=source,
                sourceArchiveUrl=f"{download}/{source}")


# Only the already published, immutable transition bundle predates numeric
# installer versions and single-directory archives. Do not exempt new builds.
LEGACY_MANIFEST = "1704b9106dca234ffcc0fec24ba7a0f7b2f695191a73a56afb42130322fac995"
CHANNEL_NOTE = "官网与 GitHub 提供同一安装包。百度网盘由维护者手动同步，请核对版本。"


def version_for_tag(tag):
    require(tag.startswith("v"), "Expected tag vX.Y.Z")
    numbers(tag[1:])
    return tag[1:]


def verify_installer(path, version, legacy=False):
    import pefile

    expected = numbers(version) + (0,)
    try:
        with pefile.PE(str(path), fast_load=True) as image:
            image.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_RESOURCE"]])
            fixed = image.VS_FIXEDFILEINFO[0]
            tables = [t.entries for group in image.FileInfo for item in group
                      for t in getattr(item, "StringTable", [])]
            require(tables, "Missing installer version strings")
            for field in ("FileVersion", "ProductVersion"):
                high, low = getattr(fixed, field + "MS"), getattr(fixed, field + "LS")
                numeric = (high >> 16, high & 65535, low >> 16, low & 65535)
                require(numeric == ((0, 0, 0, 0) if legacy else expected), f"Wrong numeric {field}")
                value = "" if legacy and field == "FileVersion" else version
                require(all(t.get(field.encode(), b"").decode().strip() == value for t in tables),
                        f"Wrong text {field}")
    except (pefile.PEFormatError, AttributeError, IndexError) as exc:
        raise ValueError("Missing or invalid Windows VERSIONINFO") from exc


def verify_source(archive, revision, version, legacy, tag_config=None):
    require(re.fullmatch("[0-9a-f]{40}", revision), "Invalid tag commit")
    prefix = f"OpenBoard-cheyuze-{version}/"
    with zipfile.ZipFile(archive) as source:
        require(source.comment == revision.encode(), "Source archive does not match the release commit")
        if legacy:
            prefix = source.namelist()[0]
        else:
            require(all(p.startswith(prefix) and ".." not in p.split("/") and "\\" not in p
                        for p in source.namelist()), "Unexpected archive root")

        def read(name):
            entry = source.getinfo(prefix + name)
            require(entry.file_size <= 2 * 1024 * 1024, f"Oversized {name}")
            return source.read(entry).decode("utf-8").replace("\r\n", "\n")

        config = read("version.txt")
        require(build_version(config) == version, "Source version mismatch")
        if tag_config is not None:
            require(config == tag_config, "Source version.txt differs from the release tag")
        notes = notes_for(read("RELEASE_NOTES.md"), version)
        if not legacy:
            require(json.loads(read("vcpkg.json"))["version-string"] == version, "Stale source vcpkg.json")
            page = read(HINTS)
            require(page == hints(page, version, notes.title, notes.summary), "Stale source startup page")
        return notes


def markdown(value):
    require(isinstance(value, str) and value.strip() and len(value.splitlines()) == 1,
            "Expected one line of release text")
    return re.sub(r"([\\\[\]*_\x60~|])", r"\\\1", html.escape(value, quote=False))


def readme_for(content, manifest, published_at):
    require(content.count(START) == content.count(END) == 1 and content.index(START) < content.index(END),
            "Missing, duplicated or reversed README release markers")
    before, rest = content.split(START)
    previous, after = rest.split(END)
    require(before.endswith("\n") and previous.startswith("\n") and previous.endswith("\n")
            and (not after or after.startswith("\n")), "README markers must be on separate lines")
    require(not re.search(r"^#{1,6}\s", previous, re.M), "README markers enclose another section")
    timestamp = dt.datetime.fromisoformat(published_at.replace("Z", "+00:00"))
    require(timestamp.tzinfo is not None, "GitHub publication timestamp must include a time zone")
    date = timestamp.astimezone(CHINA).date()
    version = manifest["version"]
    heading = f"**[{version} · {markdown(manifest['title'])}]({REPO}/releases/tag/v{version})**"
    lead = f"{date.year} 年 {date.month} 月 {date.day} 日发布。"
    # Keep the hand-edited summary on a retry of the original transition release.
    if "summary" not in manifest and previous.startswith(f"\n{heading}\n\n{lead}"):
        return content
    summary = markdown(manifest["summary"] if "summary" in manifest else manifest["notes"][1])
    return f"{before}{START}\n{heading}\n\n{lead}{summary}\n{END}{after}"


def plan_sync(tag, data, digest, published_at):
    version = version_for_tag(tag)
    require(hashlib.sha256(data).hexdigest() == digest, "Website manifest changed after verification")
    manifest = json.loads(data)
    require(all(manifest.get(k) == v for k, v in locations(version).items()), "Incorrect release URLs or version")
    require(manifest["releaseStatus"] == "published", "Not a published release")
    current = published()
    require(numbers(version) >= numbers(current["version"]), "Refusing a rollback")
    if version == current["version"]:
        require(manifest == current, "Refusing to replace an existing release")
    return readme_for(text("README.md"), manifest, published_at)


def sync(tag, path, digest, published_at):
    data = path.read_bytes()
    readme = plan_sync(tag, data, digest, published_at)
    put("README.md", readme)
    put("update.json", data)


def verify(tag, directory, revision, published_at, tag_config=None):
    version = version_for_tag(tag)
    manifest = receiver.validate(directory, version)
    data = (directory / "update.json").read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    plan_sync(tag, data, digest, published_at)
    legacy = digest == LEGACY_MANIFEST
    archive = directory / manifest["sourceArchiveName"]
    require(receiver.digest(archive) == manifest["sourceArchiveSha256"], "Source SHA-256 mismatch")
    notes = verify_source(archive, revision, version, legacy, tag_config)
    require(manifest["title"] == notes.title, "Release title does not match the source")
    if not legacy:
        require(manifest["summary"] == notes.summary and
                manifest["notes"] == [notes.title, *notes.items, CHANNEL_NOTE],
                "Release notes do not match the source")
    verify_installer(directory / f"OpenBoard-cheyuze-{version}-x64.exe", version, legacy)
    return digest



def clean_revision():
    git = ["git", "-C", str(ROOT)]
    require(not subprocess.check_output([*git, "status", "--porcelain", "--untracked-files=no"]),
            "Commit tracked changes before packaging")
    return subprocess.check_output([*git, "rev-parse", "HEAD"], text=True).strip()


def assets_for(version):
    return ROOT / "install" / "win32" / "assets" / f"v{version}"


def bundle(iscc=None, installer=None, output=None, publish_date=None):
    version = build_version(text("version.txt"))
    notes = check_build(version)
    current = published()
    require(numbers(version) > numbers(current["version"]), "Use a new version for a new package")
    revision = clean_revision()
    name = f"OpenBoard-cheyuze-{version}-x64.exe"
    target = output or assets_for(version)
    require(not target.exists(), f"Use a fresh output directory: {target}")
    target.parent.mkdir(parents=True, exist_ok=True)
    now = dt.datetime.now(CHINA)
    with tempfile.TemporaryDirectory(dir=target.parent) as work:
        staged = Path(work) / "assets"
        staged.mkdir()
        package = staged / name
        if iscc:
            product = ROOT / "build" / "win32" / "release" / "product"
            require((product / "startupHints/index.html").read_text(encoding="utf-8") == text(HINTS),
                    "Stale installed startup page. Re-run the Windows build")
            script = ROOT / "release_scripts/windows/OpenBoard-Team-Minimal.iss"
            subprocess.run([str(iscc), f"/DExpectedVersion={version}", f"/O{staged.resolve()}", str(script)],
                           cwd=script.parent, check=True)
        else:
            require(installer and installer.name == name, f"Expected {name}")
            shutil.copyfile(installer, package)
        manifest = locations(version)
        archive = staged / manifest["sourceArchiveName"]
        subprocess.run(["git", "archive", "--format=zip", f"--prefix=OpenBoard-cheyuze-{version}/",
                        f"--output={archive.resolve()}", revision], cwd=ROOT, check=True)
        checksum = receiver.digest(package)
        manifest.update({k: current[k] for k in ("baiduUrl", "baiduPassword", "feedbackUrl")})
        manifest.update(builtAt=now.date().isoformat(), publishedAt=(publish_date or now.date()).isoformat(),
                        releaseStatus="published", required=False, sha256=checksum, size=package.stat().st_size,
                        sourceArchiveSha256=receiver.digest(archive), title=notes.title, summary=notes.summary,
                        notes=[notes.title, *notes.items, CHANNEL_NOTE])
        (staged / "update.json").write_bytes(json_bytes(manifest))
        (staged / "SHA256SUMS.txt").write_bytes(f"{checksum}  {name}\n".encode())
        verify(f"v{version}", staged, revision, now.isoformat(), text("version.txt"))
        require(clean_revision() == revision, "Source changed while packaging")
        staged.rename(target)
    print(f"v{version}  {revision}\n{target}")
    return target


def draft(directory=None):
    """Explicitly upload the four verified files to an unpublished GitHub draft."""
    version = build_version(text("version.txt"))
    require(numbers(version) > numbers(published()["version"]), "Use a new version for a draft")
    tag = f"v{version}"
    revision = clean_revision()
    directory = directory or assets_for(version)
    notes = check_build(version)
    verify(tag, directory, revision, dt.datetime.now(CHINA).isoformat(), text("version.txt"))
    repo = REPO.removeprefix("https://github.com/")
    remote = subprocess.check_output(["gh", "api", f"repos/{repo}/commits/{revision}", "--jq", ".sha"], text=True)
    require(remote.strip() == revision, "Push the build commit to GitHub first")
    refs = subprocess.check_output(["gh", "api", f"repos/{repo}/git/matching-refs/tags/{tag}"])
    require(not any(ref["ref"] == f"refs/tags/{tag}" for ref in json.loads(refs)), "Tag already exists")
    body = "\n".join([notes.summary, "", *(f"- {line}" for line in notes.items)])
    files = [f"OpenBoard-cheyuze-{version}-x64.exe", locations(version)["sourceArchiveName"],
             "update.json", "SHA256SUMS.txt"]
    subprocess.run(["gh", "release", "create", tag, "--repo", repo, "--draft", "--target", revision,
                    "--title", f"OpenBoard 车厘子定制版 {version} · {notes.title}", "--notes-file", "-", *files],
                   cwd=directory, input=body.encode("utf-8"), check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("prepare", help="Set the build version from draft release notes").add_argument("version")
    check = commands.add_parser("check", help="Validate versioned build inputs")
    check.add_argument("--new", action="store_true", help="Preflight the public Windows build")
    build = commands.add_parser("bundle", help="Produce four local GitHub release assets")
    source = build.add_mutually_exclusive_group(required=True)
    source.add_argument("--iscc", type=Path, help="Compile the public installer with ISCC.exe")
    source.add_argument("--installer", type=Path, help="Use an already compiled public installer")
    build.add_argument("--output", type=Path)
    build.add_argument("--publish-date", type=dt.date.fromisoformat, help="Planned date in China, YYYY-MM-DD")
    upload = commands.add_parser("draft", help="Upload verified assets to an unpublished GitHub draft")
    upload.add_argument("--directory", type=Path)
    validate = commands.add_parser("verify", help="Validate downloaded assets before website publication")
    validate.add_argument("--directory", type=Path, required=True)
    validate.add_argument("--revision", required=True, help="Git commit resolved from the release tag")
    validate.add_argument("--tag-version-file", type=Path, required=True)
    publish = commands.add_parser("sync", help="Update README and update.json from the verified website")
    publish.add_argument("--manifest", type=Path, required=True)
    publish.add_argument("--sha256", required=True)
    for cmd in (validate, publish):
        cmd.add_argument("--tag", required=True)
        cmd.add_argument("--published-at", required=True)
    args = parser.parse_args()
    if args.command == "prepare":
        prepare(args.version)
    elif args.command == "check":
        version = build_version(text("version.txt"))
        check_build(version)
        if args.new:
            require(numbers(version) > numbers(published()["version"]), "Prepare a new version first")
            require(importlib.util.find_spec("pefile"), "Install requirements-release.txt before building")
            require(not assets_for(version).exists(), "The public release directory already exists")
            clean_revision()
        print(version)
    elif args.command == "bundle":
        bundle(args.iscc, args.installer, args.output, args.publish_date)
    elif args.command == "draft":
        draft(args.directory)
    elif args.command == "verify":
        print(verify(args.tag, args.directory, args.revision, args.published_at,
                     args.tag_version_file.read_text(encoding="utf-8")))
    elif args.command == "sync":
        sync(args.tag, args.manifest, args.sha256, args.published_at)


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, ImportError, KeyError, subprocess.CalledProcessError, zipfile.BadZipFile) as exc:
        sys.exit(f"Release error: {exc}")
