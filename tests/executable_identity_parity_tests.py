"""Verify Python and C++ canonical executable fingerprint parity and Python script support."""
import ast
import hashlib
from pathlib import Path
import struct
import sys

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts'))
import game_profiles  # noqa: E402
import ps4_module  # noqa: E402


def build_synthetic_elf(code_byte=0x90, include_comment=False):
    code = bytes([code_byte]) * 0x200
    relro = bytes([0x22]) * 0x100
    data = bytearray(0x100)
    struct.pack_into('<QQQ', data, 0, 0x50, 0x4942524f, 0x04508000)

    dynlib = bytearray(b'\x00' * 8 + b'\x00' * 24)
    dyn = b''.join(struct.pack('<QQ', t, v) for t, v in (
        (0x61000035, 0), (0x61000037, 1),
        (0x61000039, 8), (0x6100003f, 24),
        (0x61000029, 32), (0x6100002d, 0),
        (0x6100002f, 32), (0x61000031, 0),
        (0, 0),
    ))
    dyn_in_dynlib = len(dynlib)
    dynlib.extend(dyn)

    ph = [
        (1, 5, 0x1000, 0x0, 0x0, len(code), 0x1000, 0x4000),
        (0x61000010, 4, 0x1300, 0x4000, 0x4000, len(relro), 0x1000, 0x4000),
        (1, 6, 0x1500, 0x8000, 0x8000, len(data), 0x2000, 0x4000),
        (0x61000001, 4, 0x1500, 0x8000, 0x8000, 0x50, 0x50, 8),
        (2, 6, 0x1700 + dyn_in_dynlib, 0, 0, len(dyn), len(dyn), 8),
        (7, 4, 0, 0, 0, 0, 0x40, 1),
        (0x61000000, 4, 0x1700, 0, 0, len(dynlib), 0, 16),
    ]
    if include_comment:
        ph.append((0x6fffff00, 0, 0x1700 + len(dynlib), 0, 0, 0x20, 0, 16))
        ph.append((0x6fffff01, 0, 0x1700 + len(dynlib) + 0x20, 0, 0, 0x40, 0, 16))

    total = 0x1700 + len(dynlib) + (0x60 if include_comment else 0)
    elf = bytearray(total)
    struct.pack_into('<16sHHIQQQIHHHHHH', elf, 0,
                     b'\x7fELF\x02\x01\x01' + b'\x00' * 9, 0xfe10, 62, 1, 0x100, 64, 0, 0, 64, 56, len(ph), 0, 0, 0)
    for i, entry in enumerate(ph):
        struct.pack_into('<IIQQQQQQ', elf, 64 + i * 56, *entry)
    elf[0x1000:0x1000 + len(code)] = code
    elf[0x1300:0x1300 + len(relro)] = relro
    elf[0x1500:0x1500 + len(data)] = data
    elf[0x1700:0x1700 + len(dynlib)] = dynlib
    return bytes(elf), ph


def wrap_as_self(elf, ph, extra_flags=0):
    blocked = (0, 1, 2, 6)
    elf_base = 32 + len(blocked) * 32
    header_end = 64 + len(ph) * 56
    cursor = elf_base + header_end + 0x80
    out = bytearray(cursor)
    out[:4] = ps4_module.SELF_MAGIC
    struct.pack_into('<H', out, 24, len(blocked))
    out[elf_base:elf_base + header_end] = elf[:header_end]
    for i, idx in enumerate(blocked):
        p = ph[idx]
        flags = (idx << 20) | 0x800 | 0x2004 | (extra_flags if idx == 0 else 0)
        struct.pack_into('<QQQQ', out, 32 + i * 32, flags, cursor, p[5], p[5])
        out.extend(elf[p[2]:p[2] + p[5]])
        cursor += p[5]
    return bytes(out)


def main():
    checks = 0
    elf1, ph1 = build_synthetic_elf(0x90, False)
    elf2, ph2 = build_synthetic_elf(0x90, True)
    self1 = wrap_as_self(elf1, ph1)
    self2 = wrap_as_self(elf2, ph2)
    fp_elf1 = ps4_module.canonical_executable_fingerprint(elf1)
    fp_elf2 = ps4_module.canonical_executable_fingerprint(elf2)
    fp_self1 = ps4_module.canonical_executable_fingerprint(self1)
    fp_self2 = ps4_module.canonical_executable_fingerprint(self2)
    assert fp_elf1 == fp_elf2 == fp_self1 == fp_self2
    checks += 3

    elf_mut, _ = build_synthetic_elf(0x91, False)
    assert ps4_module.canonical_executable_fingerprint(elf_mut) != fp_elf1
    checks += 1

    enc_self = wrap_as_self(elf1, ph1, extra_flags=2)
    try:
        ps4_module.canonical_executable_fingerprint(enc_self)
        raise AssertionError('encrypted SELF must fail')
    except ValueError as err:
        assert 'encrypted' in str(err)
        checks += 1

    builds = {build['eboot_sha256']: (title_id, version, build)
              for title_id, profile in game_profiles.PROFILES.items() for version, build in profile['versions'].items()}
    verified = {}
    for parent in ('game/prepared', 'game/extracted', 'game/research', 'build/research/archaeology/data'):
        for eboot in sorted((ROOT / parent).glob('*/eboot.bin')):
            raw = eboot.read_bytes()
            match = builds.get(hashlib.sha256(raw).hexdigest())
            if not match or match[2]['folder'] in verified:
                continue
            title_id, version, build = match
            assert build['eboot_canonical_sha256'] is not None, (title_id, version)
            fp_self = ps4_module.canonical_executable_fingerprint(raw)
            assert fp_self == build['eboot_canonical_sha256'], (title_id, version, fp_self)
            elf_bytes = ps4_module.parse_executable(raw)[0]
            assert ps4_module.canonical_executable_fingerprint(elf_bytes) == build['eboot_canonical_sha256']
            checks += 3
            verified[build['folder']] = f'{title_id} {version}'

    for title_id, version, build in builds.values():
        state = 'actual local binary verified' if build['folder'] in verified else 'no local binary (synthetic fixtures only)'
        canonical = 'recorded' if build['eboot_canonical_sha256'] else 'none (exact SHA-256 only)'
        print(f'  {title_id} {version}: {state}, canonical fallback {canonical}')
    for script in sorted((ROOT / 'scripts').rglob('*.py')):
        ast.parse(script.read_bytes(), str(script))
        checks += 1
    import prepare_image
    assert callable(prepare_image.build)
    checks += 1
    print(f'python executable identity parity: {checks} checks, 0 failed ({len(verified)} local binaries verified)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
