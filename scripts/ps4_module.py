"""Read-only parsing of plaintext PS4 SELF executables and modules (eboot.bin, *.prx, *.elf).

Only dumps that are already decrypted (fake PKG contents) are supported; nothing is decrypted
here and every offset is range-checked before use.
"""
import base64
import hashlib
import struct

SELF_MAGIC = b'O\x15=\x1d'
ELF_IDENT = b'\x7fELF\x02\x01\x01'
PT_LOAD, PT_DYNAMIC, PT_TLS = 1, 2, 7
PT_SCE_DYNLIBDATA, PT_SCE_PROCPARAM, PT_SCE_MODULEPARAM, PT_SCE_RELRO = 0x61000000, 0x61000001, 0x61000002, 0x61000010
PT_SCE_VERSION, PT_SCE_COMMENT = 0x6fffff00, 0x6fffff01
SUPPORTED_ELF_TYPES = (0xfe10, 0xfe00, 0xfe18, 2, 3)
CANONICAL_DOMAIN = b'DCP-CANON-EXE-V1\x00'
MAX_TLS_SIZE = 1024 * 1024
DT_NEEDED = 1
ID_TAGS = {'library': (0x61000013, 0x61000015), 'module': (0x6100000d, 0x6100000f)}
ID_ALPHABET = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+-'
NID_SALT = bytes.fromhex('518d64a635ded8c1e6b039b1c3e55230')
MAX_IMAGE = 512 * 1024 * 1024


def span(data, offset, size):
    if offset < 0 or size < 0 or offset + size > len(data):
        raise ValueError(f'out of bounds: {offset:#x}+{size:#x} / {len(data):#x}')
    return data[offset:offset + size]


def unpack(fmt, data, offset):
    return struct.unpack(fmt, span(data, offset, struct.calcsize(fmt)))


def nid(name):
    digest = hashlib.sha1(name.encode('ascii') + NID_SALT).digest()[:8][::-1]
    return base64.b64encode(digest).decode().rstrip('=').replace('/', '-')


def encode_id(value):
    result = ID_ALPHABET[value & 63]
    value >>= 6
    while value:
        result = ID_ALPHABET[value & 63] + result
        value >>= 6
    return result


def _is_wrapper_only_ph(ph_type):
    return ph_type in (PT_SCE_VERSION, PT_SCE_COMMENT)


def _parse_elf_headers(data, base):
    header = unpack('<16sHHIQQQIHHHHHH', data, base)
    if header[0][:7] != ELF_IDENT or header[2] != 62:
        raise ValueError('expected little-endian x86-64 ELF')
    if header[1] not in SUPPORTED_ELF_TYPES:
        raise ValueError('unsupported ELF type')
    if header[9] != 56 or not 0 < header[10] < 256:
        raise ValueError('unsupported program headers')
    ph = [dict(zip(('type', 'flags', 'offset', 'vaddr', 'paddr', 'filesz', 'memsz', 'align'),
                   unpack('<IIQQQQQQ', data, base + header[5] + i * 56)))
          for i in range(header[10])]
    header_end = header[5] + header[10] * 56
    if header_end > MAX_IMAGE:
        raise ValueError('program header table overflow')
    return header, ph, header_end


def parse_executable(data):
    """Parse a plaintext PS4 SELF or raw decrypted x86-64 ELF.

    Returns (elf image, ELF header tuple, program headers, SELF segments, missing header indexes, format_name).
    """
    if len(data) > MAX_IMAGE:
        raise ValueError('image exceeds 512 MiB limit')
    magic = span(data, 0, 4)
    if magic == b'\x7fELF':
        header, ph, _ = _parse_elf_headers(data, 0)
        for i, p in enumerate(ph):
            if p['filesz'] and not _is_wrapper_only_ph(p['type']):
                span(data, p['offset'], p['filesz'])
        return bytes(data), header, ph, [], [], 'elf'
    if magic != SELF_MAGIC:
        raise ValueError('expected PS4 SELF or decrypted x86-64 ELF')
    count, = unpack('<H', data, 24)
    if count > 4096:
        raise ValueError('invalid SELF segment count')
    base = 32 + count * 32
    header, ph, header_end = _parse_elf_headers(data, base)
    end = max([header_end] + [p['offset'] + p['filesz'] for p in ph])
    if end > MAX_IMAGE:
        raise ValueError('image exceeds 512 MiB limit')
    elf = bytearray(end)
    elf[:header_end] = span(data, base, header_end)
    covered = [(0, header_end)]
    seen = set()
    segments = []
    for i in range(count):
        flags, off, size, mem = unpack('<QQQQ', data, 32 + i * 32)
        segments.append(dict(flags=hex(flags), offset=off, size=size))
        if not flags & 0x800:
            continue
        if flags & 2:
            raise ValueError('encrypted SELF segment is unsupported')
        if flags & 8:
            raise ValueError('compressed SELF segment is unsupported')
        index = (flags >> 20) & 4095
        if index >= len(ph):
            raise ValueError('invalid segment index')
        if index in seen:
            raise ValueError('duplicate SELF segment mapping')
        seen.add(index)
        p = ph[index]
        if size != p['filesz'] or size != mem:
            raise ValueError('unsupported blocked segment layout')
        if size:
            elf[p['offset']:p['offset'] + size] = span(data, off, size)
            covered.append((p['offset'], p['offset'] + size))
    missing = []
    for i, p in enumerate(ph):
        if p['filesz'] and not any(a <= p['offset'] and p['offset'] + p['filesz'] <= z for a, z in covered):
            missing.append(i)
            if not _is_wrapper_only_ph(p['type']):
                raise ValueError(f'required segment {i} is unavailable')
    return bytes(elf), header, ph, segments, missing, 'self'


def parse_self(data):
    """Returns (elf image, ELF header tuple, program headers, SELF segments, missing header indexes)."""
    elf, header, ph, segments, missing, _ = parse_executable(data)
    return elf, header, ph, segments, missing


def canonical_executable_fingerprint(data):
    """Validate an executable (SELF or raw ELF) and compute its deterministic canonical SHA-256 hex digest."""
    elf, header, ph, _, _, _ = parse_executable(data)
    entry = header[4]
    load_ranges = []
    has_exec_load = False
    entry_in_exec = False
    image_extent = 0
    for p in ph:
        if p['filesz'] and not _is_wrapper_only_ph(p['type']):
            span(elf, p['offset'], p['filesz'])
        if p['type'] not in (PT_LOAD, PT_SCE_RELRO):
            continue
        if p['filesz'] > p['memsz']:
            raise ValueError('segment file size exceeds memory size')
        mem_end = p['vaddr'] + p['memsz']
        if mem_end > MAX_IMAGE:
            raise ValueError('segment virtual range exceeds limit')
        image_extent = max(image_extent, mem_end)
        if p['memsz']:
            load_ranges.append((p['vaddr'], mem_end))
        if p['type'] == PT_LOAD and (p['flags'] & 1):
            has_exec_load = True
            if p['vaddr'] <= entry < p['vaddr'] + p['filesz']:
                entry_in_exec = True
    if not load_ranges or not has_exec_load or not image_extent:
        raise ValueError('missing executable load segment')
    load_ranges.sort()
    for i in range(1, len(load_ranges)):
        if load_ranges[i - 1][1] > load_ranges[i][0]:
            raise ValueError('overlapping loadable segments')
    if not entry_in_exec:
        raise ValueError('entry point outside executable load segment')

    def in_loadable(addr, length):
        return any(a <= addr and addr + length <= z for a, z in load_ranges)

    procparam = next((p for p in ph if p['type'] == PT_SCE_PROCPARAM), None)
    if not procparam or procparam['filesz'] < 24 or not in_loadable(procparam['vaddr'], procparam['filesz']):
        raise ValueError('missing or invalid PT_SCE_PROCPARAM')
    tls = next((p for p in ph if p['type'] == PT_TLS), None)
    if tls:
        if tls['filesz'] > tls['memsz'] or tls['memsz'] > MAX_TLS_SIZE:
            raise ValueError('invalid PT_TLS segment')
        if tls['filesz'] and not in_loadable(tls['vaddr'], tls['filesz']):
            raise ValueError('PT_TLS outside loadable segments')
    dyn = next((p for p in ph if p['type'] == PT_DYNAMIC), None)
    if not dyn or dyn['filesz'] < 16 or dyn['filesz'] % 16:
        raise ValueError('missing or invalid PT_DYNAMIC')
    tags = {}
    for pos in range(dyn['offset'], dyn['offset'] + dyn['filesz'], 16):
        tag, value = unpack('<QQ', elf, pos)
        if not tag:
            break
        tags[tag] = value
    dynlib = next((p for p in ph if p['type'] == PT_SCE_DYNLIBDATA), None)
    if not dynlib or not dynlib['filesz']:
        raise ValueError('missing or empty PT_SCE_DYNLIBDATA')
    for off_tag, sz_tag, stride, name in (
        (0x61000035, 0x61000037, 1, 'strtab'),
        (0x61000039, 0x6100003f, 24, 'symtab'),
        (0x61000029, 0x6100002d, 24, 'jmprel'),
        (0x6100002f, 0x61000031, 24, 'rela'),
    ):
        if off_tag not in tags or sz_tag not in tags:
            raise ValueError(f'missing dynamic metadata: {name}')
        if stride > 1 and tags[sz_tag] % stride:
            raise ValueError(f'misaligned dynamic table: {name}')
        if tags[off_tag] + tags[sz_tag] > dynlib['filesz']:
            raise ValueError(f'out-of-bounds dynamic table: {name}')

    relevant = [p for p in ph if not _is_wrapper_only_ph(p['type'])]
    digest = hashlib.sha256()
    digest.update(CANONICAL_DOMAIN)
    digest.update(ELF_IDENT)
    digest.update(struct.pack('<HHQI', header[1], header[2], entry, len(relevant)))
    for p in relevant:
        digest.update(struct.pack('<IIQQQQ', p['type'], p['flags'], p['vaddr'], p['filesz'], p['memsz'], p['align']))
        if p['filesz']:
            digest.update(span(elf, p['offset'], p['filesz']))
    return digest.hexdigest()


def parse_sfo(data):
    magic, _version, keys, values, count = unpack('<4sIIII', data, 0)
    if magic != b'\0PSF':
        raise ValueError('bad SFO signature')
    result = {}
    for i in range(count):
        key, fmt, size, _capacity, off = unpack('<HHIII', data, 20 + i * 16)
        name = data[keys + key:data.index(0, keys + key)].decode('ascii')
        raw = span(data, values + off, size)
        result[name] = struct.unpack('<I', raw)[0] if fmt == 0x404 else raw.rstrip(b'\0').decode('utf8', 'replace')
    return result


def read_module(path):
    """Parse a module's dynamic data: imports, exports, relocations and library identities."""
    source = path.read_bytes()
    elf, header, ph, _, missing, fmt = parse_executable(source)
    dp = next(p for p in ph if p['type'] == PT_DYNAMIC)
    dynamic = []
    for pos in range(dp['offset'], dp['offset'] + dp['filesz'], 16):
        tag, value = unpack('<QQ', elf, pos)
        if not tag:
            break
        dynamic.append((tag, value))
    tags = dict(dynamic)
    lp = next(p for p in ph if p['type'] == PT_SCE_DYNLIBDATA)
    blob = span(elf, lp['offset'], lp['filesz'])
    strings = span(blob, tags[0x61000035], tags[0x61000037])

    def string(offset):
        span(strings, offset, 1)
        return strings[offset:strings.index(0, offset)].decode('ascii')
    libraries, modules = {}, {}
    for tag, value in dynamic:
        for kind, table in (('library', libraries), ('module', modules)):
            if tag in ID_TAGS[kind]:
                key = encode_id(value >> 48)
                identity = (string(value & 0xffffffff), (value >> 32) & 65535)
                if key in table and table[key] != identity:
                    raise ValueError('conflicting module/library IDs')
                table[key] = identity

    def identity(name):
        parts = name.split('#')
        if len(parts) != 3:
            return None  # plain names such as module_start are not linkable
        n, lib, mod = parts
        return (n, libraries[lib], modules[mod])
    symbols = []
    table = span(blob, tags[0x61000039], tags[0x6100003f])
    for pos in range(0, len(table), 24):
        n, info, _other, section, value, size = unpack('<IBBHQQ', table, pos)
        name = string(n)
        symbols.append(dict(name=name, type=info & 15, binding=info >> 4, section=section,
                            value=value, size=size, identity=identity(name) if name else None))
    relocations = []
    for offset_tag, size_tag in ((0x61000029, 0x6100002d), (0x6100002f, 0x61000031)):
        table = span(blob, tags[offset_tag], tags[size_tag])
        if len(table) % 24:
            raise ValueError('bad relocation table size')
        for pos in range(0, len(table), 24):
            target, info, addend = unpack('<QQq', table, pos)
            relocations.append((target, info & 0xffffffff, info >> 32, addend))
    needed = [string(v) for t, v in dynamic if t == DT_NEEDED]
    return dict(elf=elf, header=header, ph=ph, tags=tags, symbols=symbols, relocs=relocations,
                identity=identity, libraries=libraries, modules=modules, needed=needed,
                sha256=hashlib.sha256(source).hexdigest(), size=len(source), missing=missing, format=fmt)


def canonical(identity, fallback=None):
    """NID#library for an import identity (NID, (library, version), module)."""
    return f'{identity[0]}#{identity[1][0]}' if identity else fallback


def procparam_sdk_version(module):
    p = next((p for p in module['ph'] if p['type'] == PT_SCE_PROCPARAM), None)
    if not p:
        return None
    return unpack('<Q', module['elf'], p['offset'] + 16)[0]
