#!/usr/bin/env python
"""Zips the addon (project/addons/godot_git) into dist/, in every edition.

Each zip unpacks to addons/godot_git/, so users can extract it straight into their Godot project.
They're one addon; they differ only in which platform libraries come with it:
- godot_git-<version>.zip: the loader edition, no libraries. Its plugin.gd downloads this
  machine's library from the GitHub release the manifest names (the recommended download).
- godot_git-<version>-<platform>.zip: one platform's library. Also what the loader downloads.
- godot_git-<version>-offline.zip: every library that's built (locally: just yours; in CI: all).
Every zip has the manifest (godot_git.manifest.json): the version, where the release is, and the
SHA256 of every file each platform zip delivers, which the loader checks before using any of them.
The license files go into all of them, and so does the addon's .gitignore, which keeps the copies and
temporary files Godot leaves next to the library on Windows out of git.

Usage: python tools/package.py [--version X] [--out DIR] [--release-url URL] [--require-all]
Called by `scons package` too.
"""

import argparse
import configparser
import hashlib
import json
import os
import subprocess
import sys
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ADDON_DIR = os.path.join(ROOT, "project", "addons", "godot_git")
ZIP_PREFIX = "addons/godot_git"
GDEXTENSION = "godot_git.gdextension"
MANIFEST = "godot_git.manifest.json"

# Extra files placed in the zip: source path -> path inside the addon folder.
EXTRA_FILES = {
    "LICENSE": "LICENSE",
    "README.md": "README.md",  # The Asset Store recommends a copy in the plugin folder.
    "thirdparty/libgit2/COPYING": "thirdparty/libgit2-COPYING.txt",
    "thirdparty/godot-cpp/LICENSE.md": "thirdparty/godot-cpp-LICENSE.md",
}

# The loader's platform keys (loader.gd's platform_key) and their .gdextension library keys.
PLATFORMS = {
    "windows.x86_64": "windows.editor.x86_64",
    "windows.arm64": "windows.editor.arm64",
    "linux.x86_64": "linux.editor.x86_64",
    "linux.arm64": "linux.editor.arm64",
    "macos": "macos.editor",
}

# Keeps Godot's leftovers out of git. Every zip has it twice: in the addon folder, and in bin/, where
# the manifest lists it so an update brings it to addons installed before it existed. The one in the
# addon folder can't be in the manifest: the loader edition's has more in it (below), and an update,
# which comes from a platform zip, would overwrite that.
GITIGNORE = ".gitignore"
BIN_GITIGNORE = "bin/.gitignore"

# In the loader edition, what each machine downloads for itself stays out of git too.
LOADER_GITIGNORE = """
# Downloaded by plugin.gd for each computer, as godot_git.manifest.json says; not committed.
/bin/
/godot_git.gdextension
/godot_git.gdextension.uid
"""

# Must not ship: MSVC import libs/symbols, and what the addon's .gitignore lists (the "~" copies
# Godot loads, temporary files, replaced libraries).
SKIP_EXTENSIONS = (".lib", ".exp", ".pdb", ".ilk", ".tmp", ".old")


def detect_version():
    version = os.environ.get("GODOT_GIT_VERSION")
    if version:
        return version
    try:
        return subprocess.check_output(
            ["git", "describe", "--tags", "--always", "--dirty"], cwd=ROOT, stderr=subprocess.DEVNULL, text=True
        ).strip()
    except (OSError, subprocess.CalledProcessError):
        return "dev"


def repository():
    return os.environ.get("GITHUB_REPOSITORY", "mssbabou/Godot-Git")


def should_skip(name):
    return name.startswith("~") or name == ".DS_Store" or name.lower().endswith(SKIP_EXTENSIONS)


def library_paths():
    """{platform key: library path in the addon} for every platform the .gdextension lists."""
    config = configparser.ConfigParser()
    config.read(os.path.join(ADDON_DIR, GDEXTENSION), encoding="utf-8")
    libraries = {key: value.strip('"').replace("res://addons/godot_git/", "") for key, value in config.items("libraries")}
    return {platform: libraries[key] for platform, key in PLATFORMS.items() if key in libraries}


def platform_files(library):
    """The files a platform's library is made of: one file, or everything in a macOS framework."""
    full = os.path.join(ADDON_DIR, library)
    if os.path.isfile(full):
        return [library]
    files = []
    for dirpath, dirnames, filenames in os.walk(full):
        dirnames.sort()
        for name in sorted(filenames):
            if not should_skip(name):
                files.append(os.path.relpath(os.path.join(dirpath, name), ADDON_DIR).replace(os.sep, "/"))
    return files


def addon_files():
    """Everything in the addon folder but the libraries and .gitignore, as paths inside it."""
    files = []
    for dirpath, dirnames, filenames in os.walk(ADDON_DIR):
        dirnames[:] = sorted(d for d in dirnames if not should_skip(d) and not (dirpath == ADDON_DIR and d == "bin"))
        for name in sorted(filenames):
            if not should_skip(name) and name not in (MANIFEST, GITIGNORE):
                files.append(os.path.relpath(os.path.join(dirpath, name), ADDON_DIR).replace(os.sep, "/"))
    return files


def file_bytes(rel, version):
    """A file as it goes into the zips."""
    with open(os.path.join(ADDON_DIR, rel), "rb") as f:
        data = f.read()
    if rel == "plugin.cfg":
        # The version the Plugins list shows: the release's, not "dev".
        data = data.replace(b'version="dev"', 'version="{}"'.format(version.lstrip("v")).encode())
    elif rel.endswith(".gdextension"):
        # Hot reload is for developing the plugin. (It isn't what makes the "~" copies: on Windows
        # the editor loads one of every extension either way, checked in 4.7.2 and 4.8.)
        data = data.replace(b"reloadable = true", b"reloadable = false")
    return data


def zip_name(version, edition):
    return "godot_git-{}{}.zip".format(version, "-" + edition if edition else "")


def make_zip(version=None, out_dir=None, require_all=False, releases_url=None, latest_url=None):
    version = version or detect_version()
    out_dir = out_dir or os.path.join(ROOT, "dist")
    # Where each version's zips are ({tag} is the version), and where to ask for the newest.
    releases_url = releases_url or "https://github.com/{}/releases/download/{{tag}}/".format(repository())
    latest_url = latest_url or "https://api.github.com/repos/{}/releases/latest".format(repository())

    libraries = library_paths()
    present = {p: lib for p, lib in libraries.items() if os.path.exists(os.path.join(ADDON_DIR, lib))}
    missing = [p for p in libraries if p not in present]
    if not present:
        raise RuntimeError("No libraries built in project/addons/godot_git/bin/. Run scons first.")
    if require_all and missing:
        raise RuntimeError("Missing libraries: {}".format(", ".join(missing)))

    base = addon_files()
    contents = {rel: file_bytes(rel, version) for rel in base}
    for rel in (f for p in present for f in platform_files(present[p])):
        contents[rel] = file_bytes(rel, version)
    stamp = (version.lstrip("v") + "\n").encode()

    extras = {}
    for src, dest in EXTRA_FILES.items():
        with open(os.path.join(ROOT, src), "rb") as f:
            extras[dest] = f.read()
    with open(os.path.join(ADDON_DIR, GITIGNORE), "rb") as f:
        gitignore = f.read().replace(b"\r\n", b"\n")  # The same bytes from any checkout.
    extras[BIN_GITIGNORE] = gitignore
    # The addon's own files, which an update rewrites (scripts, plugin.cfg, licenses); the
    # .gdextension comes with each platform instead.
    addon = {rel: contents[rel] for rel in base if not rel.startswith(GDEXTENSION)}
    addon.update(extras)
    manifest = {
        "version": version.lstrip("v"),
        "release": releases_url.replace("{tag}", version),
        "releases": releases_url,
        "latest": latest_url,
        "addon": {rel: hashlib.sha256(data).hexdigest() for rel, data in sorted(addon.items())},
        "platforms": {},
    }
    for platform, library in present.items():
        files = [GDEXTENSION] + platform_files(library)
        manifest["platforms"][platform] = {
            "zip": zip_name(version, platform.replace(".", "-")),
            "files": {rel: hashlib.sha256(contents[rel]).hexdigest() for rel in files},
        }
    manifest_bytes = (json.dumps(manifest, indent="\t") + "\n").encode()

    def write(edition, platforms, with_gdextension, own_gitignore=gitignore):
        os.makedirs(out_dir, exist_ok=True)
        out_path = os.path.join(out_dir, zip_name(version, edition))
        with zipfile.ZipFile(out_path, "w", zipfile.ZIP_DEFLATED) as zf:
            for rel in base:
                if with_gdextension or not rel.startswith(GDEXTENSION):
                    zf.writestr("{}/{}".format(ZIP_PREFIX, rel), contents[rel])
            for platform in platforms:
                for rel in platform_files(present[platform]):
                    zf.writestr("{}/{}".format(ZIP_PREFIX, rel), contents[rel])
                # Which version the library is (loader.gd's installed_version).
                zf.writestr("{}/bin/{}.version".format(ZIP_PREFIX, platform), stamp)
            zf.writestr("{}/{}".format(ZIP_PREFIX, MANIFEST), manifest_bytes)
            zf.writestr("{}/{}".format(ZIP_PREFIX, GITIGNORE), own_gitignore)
            for dest, data in extras.items():
                zf.writestr("{}/{}".format(ZIP_PREFIX, dest), data)
        print("Packaged {}".format(os.path.relpath(out_path, ROOT)))
        return out_path

    paths = [write("", [], False, gitignore + LOADER_GITIGNORE.encode())]
    for platform in present:
        paths.append(write(platform.replace(".", "-"), [platform], True))
    paths.append(write("offline", list(present), True))
    print("  libraries: {}".format(", ".join(present)))
    if missing:
        print("  not built (skipped): {}".format(", ".join(missing)))
    return paths


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--version", help="Version string for the zips' names (default: git describe)")
    parser.add_argument("--out", help="Output directory (default: dist/)")
    parser.add_argument("--releases-url", help="Where each version's zips are, with {tag} for the version (default: the GitHub releases)")
    parser.add_argument("--latest-url", help="Where the loader asks for the newest version (default: GitHub's latest release)")
    parser.add_argument("--require-all", action="store_true", help="Fail unless every platform in the .gdextension is built")
    args = parser.parse_args()
    try:
        make_zip(args.version, args.out, args.require_all, args.releases_url, args.latest_url)
    except RuntimeError as e:
        print("error: {}".format(e), file=sys.stderr)
        sys.exit(1)
