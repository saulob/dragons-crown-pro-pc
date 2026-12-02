"""Read-only report on the executables of an extracted game folder (plaintext SELF check, SDK, modules, imports).

Usage: python scripts/game_report.py <game dir>
"""
import argparse
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import game_profiles  # noqa: E402
from ps4_module import canonical_executable_fingerprint, procparam_sdk_version, read_module  # noqa: E402


def describe(path):
    module = read_module(path)
    imports = sum(1 for s in module['symbols'] if not s['section'] and s['identity'])
    exports = sum(1 for s in module['symbols'] if s['section'] and s['identity'])
    sdk = procparam_sdk_version(module)
    return module, imports, exports, sdk


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('game', type=Path)
    args = parser.parse_args()
    game = args.game
    profile = game_profiles.profile(game)
    status = 0
    names = ['eboot.bin'] + [f'sce_module/{m.name}' for m in sorted((game / 'sce_module').glob('*.prx'))]
    for name in names:
        path = game / name
        try:
            module, imports, exports, sdk = describe(path)
        except (OSError, ValueError, StopIteration, KeyError) as error:
            print(f'  {name}: not a readable plaintext SELF/ELF ({error})')
            status = 1
            continue
        fmt_label = 'decrypted ELF' if module.get('format') == 'elf' else 'plaintext SELF'
        extra = f', SDK {sdk:#x}, NEEDED {len(module["needed"])}' if sdk else ''
        print(f'  {name}: {fmt_label}, {path.stat().st_size:,} bytes, imports {imports}, exports {exports}, '
              f'relocations {len(module["relocs"])}{extra}')
        print(f'    sha256 {module["sha256"]}')
        if profile and name == profile['entry']:
            version = game_profiles.version_of(game)
            build = profile['versions'].get(version or '')
            matched, match_kind, canonical_sha, match_error = (
                game_profiles.match_eboot(build, path, module['sha256']) if build else (False, 'none', None, None)
            )
            if canonical_sha is None and match_error is None:
                try:
                    canonical_sha = canonical_executable_fingerprint(path.read_bytes())
                except (OSError, ValueError) as error:
                    match_error = str(error)
            if canonical_sha:
                print(f'    canonical_sha256 {canonical_sha}')
            elif match_error:
                print(f'    canonical_sha256 unavailable ({match_error})')
            verdict = ('matches (exact)' if match_kind == 'exact'
                       else 'matches (canonical fingerprint)' if match_kind == 'canonical'
                       else 'DOES NOT match')
            print(f'    profile: version {version or "unknown"}, entry {verdict} the profile')
            if not matched:
                status = 1
    if profile:
        missing = [m for m in profile['modules'] if not (game / 'sce_module' / m).is_file()]
        print(f'  profile modules: {", ".join(profile["modules"])}' + (f'  MISSING: {", ".join(missing)}' if missing else ''))
        status = status or int(bool(missing))
    return status


if __name__ == '__main__':
    sys.exit(main())
