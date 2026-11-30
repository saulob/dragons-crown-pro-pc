import hashlib
import json
from contextlib import contextmanager
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest
import zipfile

from jsonschema import Draft7Validator


ROOT = Path(__file__).resolve().parents[1]
MANIFEST = ROOT / "recomplauncher.json"
SCHEMA_URL = "https://recomplauncher.com/schema/recomplauncher.json"
WRAPPER = "DragonsCrownProPC-v1.6.1-windows-x64"


def strict_json(raw):
    def pairs(items):
        result = {}
        for key, value in items:
            if key in result:
                raise ValueError(f"Duplicate JSON key: {key}")
            result[key] = value
        return result

    return json.loads(raw, object_pairs_hook=pairs)


def run(*args, cwd=ROOT):
    return subprocess.run(args, cwd=cwd, capture_output=True, encoding="utf-8", errors="replace")


def git(*args):
    return subprocess.check_output(["git", "-c", f"safe.directory={ROOT.as_posix()}", *args], cwd=ROOT)


@contextmanager
def scratch_directory():
    parent = Path(tempfile.gettempdir()).resolve(strict=True)
    if parent == ROOT or ROOT in parent.parents or {".git", ".claude"} & {part.lower() for part in parent.parts}:
        raise ValueError(f"Tests require a temporary directory outside {ROOT}")
    scratch = Path(tempfile.mkdtemp(prefix="dcp-manifest-", dir=parent))
    try:
        yield scratch
    finally:
        if scratch.resolve(strict=True) != scratch or scratch.parent != parent or scratch in ROOT.parents:
            raise RuntimeError(f"Refusing to clean unexpected test directory {scratch}")
        shutil.rmtree(scratch)


class RecompLauncherTests(unittest.TestCase):
    def setUp(self):
        self.manifest = strict_json(MANIFEST.read_bytes())

    def test_official_schema(self):
        path = Path(os.environ.get("DCP_RECOMPLAUNCHER_SCHEMA", ROOT / "cache/recomplauncher/recomplauncher.schema.json"))
        self.assertTrue(path.is_file(), f"Download {SCHEMA_URL} to {path}, or set DCP_RECOMPLAUNCHER_SCHEMA")
        raw = path.read_bytes()
        schema = strict_json(raw)
        self.assertEqual(schema["$id"], SCHEMA_URL)
        Draft7Validator.check_schema(schema)
        Draft7Validator(schema).validate(self.manifest)
        print(f"Official schema SHA-256 {hashlib.sha256(raw).hexdigest()}", flush=True)

    def test_duplicate_keys(self):
        for raw in ('{"format": 1, "format": 1}', '{"start": {"args": [], "args": []}}'):
            with self.assertRaisesRegex(ValueError, "Duplicate JSON key"):
                strict_json(raw)

    def test_launch_and_install_contract(self):
        manifest = self.manifest
        self.assertEqual(manifest["$schema"], SCHEMA_URL)
        self.assertEqual(manifest["repo"], "saulob/dragons-crown-pro-pc")
        self.assertIn("recomplauncher.com/game/dragons-crown-pro-pc", (ROOT / "README.md").read_text(encoding="utf-8"))
        programs = ["dragons_crown_pro.exe", "DragonsCrownProPC-x86_64.AppImage"]
        self.assertEqual(manifest["start"], {"program": programs, "args": ["--dcp-skip-launcher"]})
        self.assertEqual(manifest["prepare"]["program"], programs)
        self.assertEqual(manifest["prepare"]["args"], ["--dcp-prepare", "--game={input:game}", "--update={input:update}"])
        self.assertEqual(manifest["settings"][0]["choices"][1]["args"], ["--launcher"])
        self.assertEqual(manifest["inputs"][0]["formats"], [{"type": "file", "extensions": ["pkg"]}, {"type": "folder"}])
        self.assertTrue(manifest["inputs"][1]["optional"])
        self.assertEqual(manifest["inputs"][1]["formats"], [{"type": "file", "extensions": ["pkg"]}])

    def test_settings_and_saves(self):
        self.assertEqual(self.manifest["config"], [{"id": "main", "format": "ini", "file": [{"path": "{data}/user/dcp.ini"}]}])
        settings = (ROOT / "launcher/settings.cpp").read_text(encoding="utf-8")
        keys = (ROOT / "launcher/settings.h").read_text(encoding="utf-8")
        expected = {
            "display_mode": {"windowed", "borderless"},
            "vsync": {"0", "1"},
            "controller_prompts": {"playstation", "xbox"},
            "controller_rumble": {"0", "1"},
            "skip_intro": {"0", "1"},
        }
        declared = {setting["id"]: setting for setting in self.manifest["settings"] if setting.get("in") != "args"}
        self.assertEqual(declared.keys(), expected.keys())
        for key, values in expected.items():
            with self.subTest(key=key):
                symbol = re.search(r'(k\w+Key)\[\] = "' + key + r'"', keys)[1]
                default = re.search(r'\{' + symbol + r', "([^"]+)"\}', settings)[1]
                self.assertEqual(declared[key]["defaults"], {key: default})
                self.assertEqual({choice["set"][key] for choice in declared[key]["choices"]}, values)
                if values != {"0", "1"}:
                    options = re.search(r'if \(key == ' + symbol + r'\) \{\s*return one_of\(\{([^}]+)\}', settings)[1]
                    self.assertEqual(set(json.loads(f"[{options}]")), values)
        self.assertEqual(self.manifest["saves"], ["{data}/user/savedata"])
        self.assertIn('#define CAMPAIGN_SAVES "savedata"', (ROOT / "src/runtime_savedata.c").read_text(encoding="utf-8"))

    def test_published_windows_updater(self):
        sources = ("update_paths.cpp", "update_zip.cpp", "install_transaction.cpp", "update_job.cpp",
                   "update_platform.cpp", "sha256.cpp")
        paths = [f"launcher/updater/{source}" for source in sources]
        tags = [tag for tag in git("tag", "--list").decode().splitlines()
                if re.fullmatch(r"v\d+\.\d+\.\d+", tag) and (0, 7, 0) <= tuple(map(int, tag[1:].split("."))) <= (1, 6, 0)]
        self.assertIn("v1.6.0", tags)
        self.assertIn("v0.7.0", tags)
        published = [git("show", f"v1.6.0:{path}") for path in paths]
        for tag in tags:
            with self.subTest(tag=tag):
                self.assertEqual([git("show", f"{tag}:{path}") for path in paths], published)
        self.assertIn(b'".json"', published[0])
        self.assertNotIn(b"recomplauncher.json", published[0])
        extract = published[1].split(b"bool ResolveStagingRoot", 1)[0]
        self.assertIn(b"if (IsProtectedRelativePath(normalized))", extract)
        self.assertLess(extract.index(b"IsProtectedRelativePath(normalized)"), extract.index(b"extract_to_mem"))
        print(f"Published Windows ZIP extraction and install sources matched across {len(tags)} tags", flush=True)
        with scratch_directory() as scratch:
            for source, contents in zip(sources, published):
                (scratch / source).write_bytes(contents)
            self.run_published_updater(scratch, sources)

    def run_published_updater(self, scratch, sources):
        launcher = ROOT / "launcher"
        miniz = launcher / "updater/third_party/miniz/miniz.c"
        c = run(os.environ.get("CC", "clang"), "-w", "-c", str(miniz), "-o", "miniz.o", cwd=scratch)
        self.assertEqual(c.returncode, 0, c.stderr)
        (scratch / "probe.cpp").write_text(r'''
#include "updater/install_transaction.h"
#include "updater/update_zip.h"
#include <fstream>
#include <iostream>

using namespace trg::update;
namespace fs = std::filesystem;

int main() {
    std::string error;
    if (ExtractZip("opted-in.zip", "rejected", {}, error) ||
        error.find("protected path: DragonsCrownProPC-v1.6.1-windows-x64/recomplauncher.json.") == std::string::npos) {
        std::cerr << error;
        return 1;
    }
    if (!ExtractZip("bridge.zip", "extracted", {}, error)) {
        std::cerr << error;
        return 2;
    }
    const auto here = fs::current_path();
    UpdateJob job;
    job.parent_pid = 1;
    job.install_dir = here / "installed";
    job.backup_dir = here / "backup";
    job.manifest_file = here / "file-list.txt";
    job.log_file = here / "updater.log";
    job.restart_executable = job.install_dir / "dragons_crown_pro.exe";
    if (!ResolveStagingRoot(here / "extracted", {"dragons_crown_pro.exe"}, job.staging_dir, error) ||
        !ValidateStaging(job.staging_dir, {"dragons_crown_pro.exe"}, error)) {
        std::cerr << error;
        return 3;
    }
    {
        std::ofstream list(job.manifest_file);
        for (const auto& path : ListStagingFiles(job.staging_dir, error)) list << path << '\n';
    }
    const auto result = InstallFiles(job, {}, false);
    if (result.status != InstallStatus::kSuccess) {
        std::cerr << result.error;
        return 4;
    }
    return 0;
}
''', encoding="utf-8")
        binary = scratch / ("probe.exe" if os.name == "nt" else "probe")
        libraries = ["-lshell32"] if os.name == "nt" else []
        cpp = run(os.environ.get("CXX", "clang++"), "-std=c++20", "-Wall", "-Wextra", "-I", str(launcher),
                  "probe.cpp", *sources, "miniz.o", *libraries, "-o", binary.name, cwd=scratch)
        self.assertEqual(cpp.returncode, 0, cpp.stderr)
        self.assertNotIn("warning:", cpp.stderr)
        for name in ("bridge", "opted-in"):
            with zipfile.ZipFile(scratch / f"{name}.zip", "w") as archive:
                archive.writestr(f"{WRAPPER}/dragons_crown_pro.exe", b"new application")
                archive.writestr(f"{WRAPPER}/trg-updater.exe", b"new updater")
                if name == "opted-in":
                    archive.write(MANIFEST, f"{WRAPPER}/{MANIFEST.name}")
        installed = scratch / "installed"
        original = {"dragons_crown_pro.exe": b"old application", "trg-updater.exe": b"old updater",
                    "user/dcp.ini": b"settings", "user/savedata/save.dat": b"save", "game/eboot.bin": b"game"}
        for relative, content in original.items():
            file = installed / relative
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_bytes(content)
        probe = run(str(binary), cwd=scratch)
        self.assertEqual(probe.returncode, 0, probe.stdout + probe.stderr)
        self.assertEqual((installed / "dragons_crown_pro.exe").read_bytes(), b"new application")
        self.assertEqual((installed / "trg-updater.exe").read_bytes(), b"new updater")
        for relative in ("user/dcp.ini", "user/savedata/save.dat", "game/eboot.bin"):
            self.assertEqual((installed / relative).read_bytes(), original[relative])
        self.assertFalse((installed / MANIFEST.name).exists())

    def test_release_layout(self):
        windows = (ROOT / "tools/package.ps1").read_text(encoding="utf-8")
        linux = (ROOT / "tools/package-linux.sh").read_text(encoding="utf-8")
        self.assertIn('[switch]$RecompLauncherManifest', windows)
        self.assertIn('GetEntry("$name/$RecompManifest")', windows)
        self.assertIn('cmp -s "$root/recomplauncher.json" "$dir/recomplauncher.json"', linux)
        self.assertIn('install -m644 recomplauncher.json "$appdir/recomplauncher.json"', linux)
        self.assertIn('check_appdir "$work/written/squashfs-root"', linux)
        self.assertIn('max_glibc=2.31', linux)

    def test_synthetic_package(self):
        with scratch_directory() as scratch:
            if os.name == "nt":
                self.verify_windows(scratch)
            else:
                self.verify_linux(scratch)

    def verify_windows(self, scratch):
        with zipfile.ZipFile(scratch / "release.zip", "w") as archive:
            archive.write(MANIFEST, f"{WRAPPER}/{MANIFEST.name}")
        with zipfile.ZipFile(scratch / "release.zip") as archive:
            self.assertEqual(archive.namelist(), [f"{WRAPPER}/{MANIFEST.name}"])
            self.assertEqual(archive.read(archive.namelist()[0]), MANIFEST.read_bytes())

        path = scratch / MANIFEST.name
        check = ["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
                 str(ROOT / "tools/package.ps1"), "-VerifyOnly", str(scratch)]
        path.write_bytes(MANIFEST.read_bytes())
        bridge = run(*check)
        self.assertIn("forbidden JSON: recomplauncher.json", bridge.stdout + bridge.stderr)
        opted_in = run(*check, "-RecompLauncherManifest")
        self.assertIn("missing: dragons_crown_pro.exe", opted_in.stdout + opted_in.stderr)
        self.assertNotIn("recomplauncher.json", opted_in.stdout + opted_in.stderr)
        path.write_text("{}", encoding="utf-8")
        (scratch / "licenses").mkdir()
        (scratch / "licenses/foreign.JSON").write_text("{}", encoding="utf-8")
        bad = run(*check, "-RecompLauncherManifest")
        self.assertIn("invalid manifest: recomplauncher.json", bad.stdout + bad.stderr)
        self.assertIn("forbidden JSON: licenses\\foreign.JSON", bad.stdout + bad.stderr)

    def verify_linux(self, scratch):
        appdir = scratch / "AppDir 日本"
        command_dir = scratch / "another working directory"
        command_dir.mkdir()
        for relative in ("Dragon's_Crown_Pro_PC.desktop", "dragons-crown-pro-pc.png",
                         "usr/bin/assets/launcher/header-art.png", "usr/bin/assets/launcher/home_background.png",
                         "usr/bin/assets/launcher/sponsor-heart.png", "usr/share/doc/DragonsCrownProPC/README.txt",
                         "usr/share/licenses/DragonsCrownProPC/THIRD-PARTY-LICENSES.txt",
                         "usr/share/licenses/DragonsCrownProPC/NotoSansTC/LICENSE-NotoSansTC.txt",
                         "usr/share/licenses/DragonsCrownProPC/NotoSansKR/LICENSE-NotoSansKR.txt"):
            path = appdir / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.touch()
        stub = appdir / "usr/bin/dragons_crown_pro"
        stub.write_text('#!/bin/sh\nprintf "%s\\n" "$PWD" "$APPIMAGE" "$@"\n', encoding="utf-8")
        apprun = appdir / "AppRun"
        template = (ROOT / "packaging/linux/AppRun").read_text(encoding="utf-8")
        apprun.write_text(template.replace("@GLIBCXX_NEED@", "0").replace("@GCC_NEED@", "0"), encoding="utf-8")
        for path in (stub, apprun):
            path.chmod(0o755)
        original = scratch / "Original 日本.AppImage"
        result = run("env", f"APPIMAGE={original}", str(apprun), "--game=game data 日本", cwd=command_dir)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.splitlines(), [str(command_dir), str(original), "--game=game data 日本"])
        shutil.copyfile(MANIFEST, appdir / MANIFEST.name)
        check = ("bash", str(ROOT / "tools/package-linux.sh"), "--verify", str(appdir))
        valid = run(*check)
        self.assertEqual(valid.returncode, 0, valid.stdout + valid.stderr)
        (appdir / MANIFEST.name).write_text("{}", encoding="utf-8")
        (appdir / "usr/share/doc/foreign.JSON").write_text("{}", encoding="utf-8")
        bad = run(*check)
        self.assertNotEqual(bad.returncode, 0)
        self.assertIn("missing or invalid AppDir root recomplauncher.json", bad.stderr)
        self.assertIn("forbidden JSON: usr/share/doc/foreign.JSON", bad.stderr)


if __name__ == "__main__":
    unittest.main(verbosity=2)
