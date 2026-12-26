import copy
import hashlib
import json
from contextlib import contextmanager
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[1]
MANIFEST = ROOT / "recomplauncher.json"
SCHEMA_URL = "https://recomplauncher.com/schema/recomplauncher.json"
WRAPPER = "DragonsCrownProPC-v1.6.1-windows-x64"
NEXT_WRAPPER = "DragonsCrownProPC-v1.7.0-windows-x64"
UPDATER_SOURCES = ("update_paths.cpp", "update_zip.cpp", "install_transaction.cpp", "update_job.cpp",
                   "update_platform.cpp", "sha256.cpp")
UPDATER_SOURCES_161 = UPDATER_SOURCES + ("version.cpp",)


def strict_json(raw):
    def pairs(items):
        result = {}
        for key, value in items:
            if key in result:
                raise ValueError(f"Duplicate JSON key: {key}")
            result[key] = value
        return result

    return json.loads(raw, object_pairs_hook=pairs)


ANNOTATIONS = {'$schema', '$id', 'title', 'description', 'default', 'examples', 'deprecated', 'deprecationMessage',
               '$comment', 'definitions'}
KEYWORDS = {'type', 'properties', 'required', 'additionalProperties', 'enum', 'const', 'pattern', 'items', 'minItems',
            'maxItems', 'uniqueItems', 'minLength', 'minimum', 'maximum', 'exclusiveMinimum', '$ref', 'allOf', 'anyOf',
            'if', 'then', 'else', 'not', 'propertyNames'}


class UnsupportedSchema(Exception):
    pass


def json_type(value):
    if value is None:
        return 'null'
    if isinstance(value, bool):
        return 'boolean'
    if isinstance(value, int):
        return 'integer'
    if isinstance(value, float):
        return 'number'
    if isinstance(value, str):
        return 'string'
    if isinstance(value, list):
        return 'array'
    if isinstance(value, dict):
        return 'object'
    raise TypeError(value)


def json_equal(a, b):
    if json_type(a) in ('integer', 'number') and json_type(b) in ('integer', 'number'):
        return a == b
    if json_type(a) != json_type(b):
        return False
    if isinstance(a, list):
        return len(a) == len(b) and all(json_equal(x, y) for x, y in zip(a, b))
    if isinstance(a, dict):
        return a.keys() == b.keys() and all(json_equal(a[k], b[k]) for k in a)
    return a == b


def has_type(value, wanted):
    actual = json_type(value)
    return actual == wanted or (wanted == 'number' and actual == 'integer') or (
        wanted == 'integer' and actual == 'number' and float(value).is_integer())


def validate(instance, schema, root, path='$'):
    errors = []
    if schema is True:
        return errors
    if schema is False:
        return [f'{path}: not allowed']
    unknown = set(schema) - KEYWORDS - ANNOTATIONS
    if unknown:
        raise UnsupportedSchema(f'{path}: schema keywords this validator does not implement: {sorted(unknown)}')
    if '$ref' in schema:
        ref = schema['$ref']
        if not ref.startswith('#/'):
            raise UnsupportedSchema(f'{path}: external $ref {ref}')
        target = root
        for part in ref[2:].split('/'):
            target = target[part.replace('~1', '/').replace('~0', '~')]
        return validate(instance, target, root, path)
    if 'type' in schema:
        types = schema['type'] if isinstance(schema['type'], list) else [schema['type']]
        if not any(has_type(instance, t) for t in types):
            return [f'{path}: {json_type(instance)} is not {types}']
    if 'enum' in schema and not any(json_equal(instance, option) for option in schema['enum']):
        errors.append(f'{path}: {instance!r} not in {schema["enum"]}')
    if 'const' in schema and not json_equal(instance, schema['const']):
        errors.append(f'{path}: {instance!r} is not {schema["const"]!r}')
    if isinstance(instance, str):
        if 'pattern' in schema and not re.search(schema['pattern'], instance):
            errors.append(f'{path}: {instance!r} does not match {schema["pattern"]}')
        if 'minLength' in schema and len(instance) < schema['minLength']:
            errors.append(f'{path}: shorter than {schema["minLength"]}')
    if json_type(instance) in ('integer', 'number'):
        if 'minimum' in schema and instance < schema['minimum']:
            errors.append(f'{path}: below {schema["minimum"]}')
        if 'maximum' in schema and instance > schema['maximum']:
            errors.append(f'{path}: above {schema["maximum"]}')
        if 'exclusiveMinimum' in schema and instance <= schema['exclusiveMinimum']:
            errors.append(f'{path}: not above {schema["exclusiveMinimum"]}')
    if isinstance(instance, list):
        if 'minItems' in schema and len(instance) < schema['minItems']:
            errors.append(f'{path}: fewer than {schema["minItems"]} items')
        if 'maxItems' in schema and len(instance) > schema['maxItems']:
            errors.append(f'{path}: more than {schema["maxItems"]} items')
        if schema.get('uniqueItems') and any(json_equal(a, b) for i, a in enumerate(instance) for b in instance[i + 1:]):
            errors.append(f'{path}: items are not unique')
        if 'items' in schema:
            items = schema['items']
            if isinstance(items, list):
                raise UnsupportedSchema(f'{path}: tuple items')
            for i, item in enumerate(instance):
                errors += validate(item, items, root, f'{path}[{i}]')
    if isinstance(instance, dict):
        properties = schema.get('properties', {})
        for key in schema.get('required', []):
            if key not in instance:
                errors.append(f'{path}: {key} is required')
        for key, value in instance.items():
            if key in properties:
                errors += validate(value, properties[key], root, f'{path}.{key}')
            elif 'additionalProperties' in schema:
                errors += validate(value, schema['additionalProperties'], root, f'{path}.{key}')
            if 'propertyNames' in schema:
                errors += validate(key, schema['propertyNames'], root, f'{path} key {key!r}')
    for sub in schema.get('allOf', []):
        errors += validate(instance, sub, root, path)
    if 'anyOf' in schema and not any(not validate(instance, sub, root, path) for sub in schema['anyOf']):
        errors.append(f'{path}: matches none of anyOf')
    if 'not' in schema and not validate(instance, schema['not'], root, path):
        errors.append(f'{path}: matches the "not" schema')
    if 'if' in schema:
        branch = 'then' if not validate(instance, schema['if'], root, path) else 'else'
        if branch in schema:
            errors += validate(instance, schema[branch], root, path)
    return errors


def run(*args, cwd=ROOT, env=None):
    return subprocess.run(args, cwd=cwd, env=env, capture_output=True, encoding="utf-8", errors="replace")


def toolchain_folders():
    """Where tools/_common.ps1 finds the project's CLANG64 toolchain. Linux has it in PATH."""
    if os.name != "nt":
        return []
    return [Path(root) / "clang64/bin" for root in (os.environ.get("MSYS2_ROOT"), "C:/msys64", "D:/msys64") if root]


def find_compiler(variable, program, environ=os.environ, folders=None):
    """CC or CXX, then the project's toolchain, then PATH. A missing compiler fails the tests that need one."""
    chosen = environ.get(variable)
    if chosen:
        candidates = [shutil.which(chosen, path=environ.get("PATH"))]
    else:
        candidates = [shutil.which(program, path=str(folder)) for folder in (toolchain_folders() if folders is None else folders)]
        candidates.append(shutil.which(program, path=environ.get("PATH")))
    for path in candidates:
        if path:
            return path
    raise FileNotFoundError(f"{variable}={chosen} is not a program" if chosen else
                            f"no {program}: install the project's toolchain (tools/setup.ps1) or set {variable}")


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
        self.assertEqual(validate(self.manifest, schema, schema), [])
        for name, mutate in {
            "unknown top-level key": lambda m: m.__setitem__("launcher", {}),
            "format 2": lambda m: m.__setitem__("format", 2),
            "unknown input role": lambda m: m["inputs"][0].__setitem__("role", "patch"),
            "start without program": lambda m: m["start"].pop("program"),
            "saves not a list": lambda m: m.__setitem__("saves", "{data}/user/savedata"),
        }.items():
            changed = copy.deepcopy(self.manifest)
            mutate(changed)
            self.assertTrue(validate(changed, schema, schema), name)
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
        self.assertEqual(manifest["start"], {"program": programs, "args": ["--dcp-skip-launcher"], "opens": "game"})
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

    def test_compiler_choice(self):
        with scratch_directory() as scratch:
            suffix = ".exe" if os.name == "nt" else ""
            programs = {}
            for folder in ("chosen", "build", "path"):
                (scratch / folder).mkdir()
                programs[folder] = scratch / folder / f"clang{suffix}"
                programs[folder].write_bytes(b"")
                programs[folder].chmod(0o755)

            def choose(environ, *folders):
                return find_compiler("CC", "clang", environ, folders)

            path, build = str(programs["path"].parent), str(programs["build"].parent)
            same = lambda a, b: self.assertEqual(os.path.normcase(a), os.path.normcase(str(b)))
            same(choose({"CC": str(programs["chosen"]), "PATH": path}, build), programs["chosen"])
            same(choose({"PATH": path}, build), programs["build"])
            same(choose({"PATH": ""}, build), programs["build"])
            same(choose({"PATH": path}), programs["path"])
            same(choose({"PATH": path}, str(scratch / "gone")), programs["path"])
            for environ in ({"PATH": str(scratch)}, {"PATH": path, "CC": str(scratch / "gone" / "clang")}):
                with self.assertRaises(FileNotFoundError):
                    choose(environ)

    def test_published_windows_updater(self):
        sources = UPDATER_SOURCES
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
            self.run_updater_probe(scratch, accepts_manifest=False)

    def run_updater_probe(self, scratch, accepts_manifest):
        sources = UPDATER_SOURCES_161 if accepts_manifest else UPDATER_SOURCES
        wrapper = NEXT_WRAPPER if accepts_manifest else WRAPPER
        launcher = ROOT / "launcher"
        miniz = launcher / "updater/third_party/miniz/miniz.c"
        cc, cxx = find_compiler("CC", "clang"), find_compiler("CXX", "clang++")
        # The compilers and the probe load their own DLLs from the toolchain's folder.
        env = {**os.environ, "PATH": os.pathsep.join((str(Path(cxx).parent), os.environ.get("PATH", "")))}
        c = run(cc, "-w", "-c", str(miniz), "-o", "miniz.o", cwd=scratch, env=env)
        self.assertEqual(c.returncode, 0, c.stderr)
        probe_source = r'''
#include "updater/install_transaction.h"
#include "updater/update_zip.h"
#include <fstream>
#include <iostream>

using namespace trg::update;
namespace fs = std::filesystem;

int main() {
    std::string error;
    if (@REJECTS@ && (ExtractZip("opted-in.zip", "rejected", {}, error) ||
        error.find("protected path: @WRAPPER@/recomplauncher.json.") == std::string::npos)) {
        std::cerr << error;
        return 1;
    }
    if (!ExtractZip("@ZIP@.zip", "extracted", {}, error)) {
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
'''
        (scratch / "probe.cpp").write_text(
            probe_source.replace("@REJECTS@", "false" if accepts_manifest else "true").replace("@WRAPPER@", wrapper)
            .replace("@ZIP@", "opted-in" if accepts_manifest else "bridge"), encoding="utf-8")
        binary = scratch / ("probe.exe" if os.name == "nt" else "probe")
        libraries = ["-lshell32"] if os.name == "nt" else []
        cpp = run(cxx, "-std=c++20", "-Wall", "-Wextra", "-I", str(launcher),
                  "probe.cpp", *sources, "miniz.o", *libraries, "-o", binary.name, cwd=scratch, env=env)
        self.assertEqual(cpp.returncode, 0, cpp.stderr)
        self.assertNotIn("warning:", cpp.stderr)
        for name in ("bridge", "opted-in"):
            with zipfile.ZipFile(scratch / f"{name}.zip", "w") as archive:
                archive.writestr(f"{wrapper}/dragons_crown_pro.exe", b"new application")
                archive.writestr(f"{wrapper}/trg-updater.exe", b"new updater")
                if name == "opted-in":
                    archive.write(MANIFEST, f"{wrapper}/{MANIFEST.name}")
        installed = scratch / "installed"
        original = {"dragons_crown_pro.exe": b"old application", "trg-updater.exe": b"old updater",
                    "user/dcp.ini": b"settings", "user/savedata/save.dat": b"save", "game/eboot.bin": b"game",
                    "user/character_integrity/state.bin": b"integrity", "user/trophy/trophy.dat": b"trophy",
                    "logs/dcp.log": b"log"}
        for relative, content in original.items():
            file = installed / relative
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_bytes(content)
        probe = run(str(binary), cwd=scratch, env=env)
        self.assertEqual(probe.returncode, 0, probe.stdout + probe.stderr)
        self.assertEqual((installed / "dragons_crown_pro.exe").read_bytes(), b"new application")
        self.assertEqual((installed / "trg-updater.exe").read_bytes(), b"new updater")
        for relative in ("user/dcp.ini", "user/savedata/save.dat", "game/eboot.bin", "user/character_integrity/state.bin",
                         "user/trophy/trophy.dat", "logs/dcp.log"):
            self.assertEqual((installed / relative).read_bytes(), original[relative])
        if accepts_manifest:
            self.assertEqual((installed / MANIFEST.name).read_bytes(), MANIFEST.read_bytes())
        else:
            self.assertFalse((installed / MANIFEST.name).exists())

    def test_release_layout(self):
        windows = (ROOT / "tools/package.ps1").read_text(encoding="utf-8")
        release = (ROOT / "tools/package-release.ps1").read_text(encoding="utf-8")
        linux = (ROOT / "tools/package-linux.sh").read_text(encoding="utf-8")
        self.assertNotIn("[switch]$RecompLauncherManifest", windows + release)
        self.assertIn("[switch]$OmitRecompLauncherManifest", windows)
        self.assertIn("[switch]$OmitRecompLauncherManifest", release)
        self.assertIn("$IncludeManifest = -not $OmitRecompLauncherManifest", windows)
        self.assertIn("-OmitRecompLauncherManifest", release.split("$windowsArgs", 1)[1])
        self.assertIn('GetEntry("$name/$RecompManifest")', windows)
        self.assertIn('cmp -s "$root/recomplauncher.json" "$dir/recomplauncher.json"', linux)
        self.assertIn('install -m644 recomplauncher.json "$appdir/recomplauncher.json"', linux)
        self.assertIn('check_appdir "$work/written/squashfs-root"', linux)
        self.assertIn('max_glibc=2.31', linux)

    def test_release_asset_names(self):
        windows = (ROOT / "tools/package.ps1").read_text(encoding="utf-8")
        release = (ROOT / "tools/package-release.ps1").read_text(encoding="utf-8")
        names = [re.search(r'\$name = "([^"]+)"', windows)[1], re.search(r'\$linuxName = "([^"]+)"', release)[1]]
        self.assertEqual(names, ["DragonsCrownProPC-v$version-windows-x64", "DragonsCrownProPC-v$version-x86_64"])
        self.assertRegex(names[0].lower(), r"windows.*x64")
        self.assertIn("x86_64", names[1])
        for name in names:
            self.assertNotRegex(name.lower(), r"debug|symbols|pdb|source")
        programs = self.manifest["start"]["program"]
        self.assertEqual(programs[0], "dragons_crown_pro.exe")
        self.assertTrue(programs[1].endswith(".AppImage"))

    def test_published_v161_updater_accepts_manifest(self):
        paths = [f"launcher/updater/{source}" for source in UPDATER_SOURCES_161]
        published = [git("show", f"v1.6.1:{path}") for path in paths]
        current = [(ROOT / path).read_bytes() for path in paths]
        for name, sources in (("v1.6.1", published), ("this tree", current)):
            with self.subTest(updater=name), scratch_directory() as scratch:
                for source, contents in zip(UPDATER_SOURCES_161, sources):
                    (scratch / source).write_bytes(contents)
                self.run_updater_probe(scratch, accepts_manifest=True)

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
        default = run(*check)
        self.assertIn("missing: dragons_crown_pro.exe", default.stdout + default.stderr)
        self.assertNotIn("recomplauncher.json", default.stdout + default.stderr)
        bridge = run(*check, "-OmitRecompLauncherManifest")
        self.assertIn("forbidden JSON: recomplauncher.json", bridge.stdout + bridge.stderr)
        path.unlink()
        missing = run(*check)
        self.assertIn("missing: recomplauncher.json", missing.stdout + missing.stderr)
        path.write_text("{}", encoding="utf-8")
        (scratch / "licenses").mkdir()
        (scratch / "licenses/foreign.JSON").write_text("{}", encoding="utf-8")
        bad = run(*check)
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
    result = unittest.main(verbosity=2, exit=False).result
    passed = result.wasSuccessful() and result.testsRun > 0 and not result.skipped
    if len(sys.argv) == 1:
        sys.stderr.flush()
        print(f"GROUP|recomplauncher-manifest|{'PASS' if passed else 'FAIL'}|tests={result.testsRun}", flush=True)
    sys.exit(0 if passed else 1)
