/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "boot_tables.h"

#include <stdlib.h>
#include <string.h>

static int read64(FILE *f, uint64_t *out) {
    unsigned char b[8];
    if (fread(b, 1, 8, f) != 8) return 0;
    uint64_t n = 0;
    for (int i = 7; i >= 0; --i) n = (n << 8) | b[i];
    *out = n;
    return 1;
}

#define READ(f, value) do { if (!read64((f), &(value))) return "truncated boot file"; } while (0)

const char *boot_tables_read_header(FILE *f, BootTables *b) {
    memset(b, 0, sizeof(*b));
    char magic[8];
    if (fread(magic, 1, 8, f) != 8 || memcmp(magic, "DCPBOOT1", 8)) return "bad boot file signature";
    READ(f, b->size); READ(f, b->entry); READ(f, b->segment_count); READ(f, b->reloc_count);
    READ(f, b->import_count); READ(f, b->capabilities);
    if (b->capabilities & ~UINT64_C(1)) return "unknown runtime capabilities";
    return NULL;
}

int boot_tables_mapped(const BootSegment *segments, uint64_t count, uint64_t address, uint64_t bytes) {
    for (uint64_t i = 0; i < count; ++i)
        if (address >= segments[i].address && bytes <= segments[i].size &&
            address - segments[i].address <= segments[i].size - bytes) return 1;
    return 0;
}

int boot_tables_executable(const BootTables *b, uint64_t address) {
    for (uint64_t s = 0; s < b->segment_count; ++s)
        if ((b->segments[s].flags & 1) && address >= b->segments[s].address &&
            address - b->segments[s].address < b->segments[s].size) return 1;
    return 0;
}

static int in_module(const BootTables *b, uint64_t address) {
    for (uint64_t m = 0; m < b->module_count; ++m)
        if (address >= b->modules[m].base && address - b->modules[m].base < b->modules[m].size) return 1;
    return 0;
}

const char *boot_tables_read_tables(FILE *f, uint64_t page_size, BootTables *b) {
    const uint64_t size = b->size, ns = b->segment_count, nr = b->reloc_count, imports = b->import_count;
    if (!size || size > 512*1024*1024 || b->entry >= size || !ns || ns > 64 || nr > 1000000 || imports > 100000)
        return "boot file limits exceeded";
    b->bindings = calloc(imports ? imports : 1, sizeof(*b->bindings));
    b->binding_kinds = calloc(imports ? imports : 1, sizeof(*b->binding_kinds));
    if (!b->bindings || !b->binding_kinds) return "allocation failed";
    READ(f, b->procparam);
    for (int i = 0; i < 4; ++i) READ(f, b->main_tls[i]);
    READ(f, b->module_count);
    if (!b->module_count || b->module_count > BOOT_TABLES_MAX_MODULES) return "invalid module count";
    for (uint64_t m = 0; m < b->module_count; ++m) {
        BootModule *x = &b->modules[m];
        READ(f, x->base); READ(f, x->size); READ(f, x->init); READ(f, x->tls_address);
        READ(f, x->tls_memsz); READ(f, x->tls_filesz); READ(f, x->tls_module);
    }
    READ(f, b->binding_count);
    const uint64_t *tls = b->main_tls;
    if (tls[1] > tls[2] || tls[2] > 1024*1024 || tls[0] > size || tls[1] > size - tls[0] || (tls[3] & (tls[3] - 1)) ||
        tls[3] > 4096)
        return "invalid eboot TLS metadata";
    for (uint64_t m = 0; m < b->module_count; ++m) {
        const BootModule *x = &b->modules[m];
        if (x->base >= size || !x->size || x->size > size - x->base || x->init < x->base || x->init - x->base >= x->size ||
            (x->tls_module && (x->tls_address >= size || x->tls_memsz > size - x->tls_address || x->tls_memsz > 1024*1024 ||
                               x->tls_filesz > x->tls_memsz || x->tls_module < 2 || x->tls_module > 7)))
            return "invalid linked module metadata";
    }
    if (b->binding_count > imports) return "invalid binding count";
    for (uint64_t i = 0; i < b->binding_count; ++i) {
        uint64_t index, address, kind;
        READ(f, index); READ(f, address); READ(f, kind);
        if (index >= imports || !in_module(b, address) || (kind != 1 && kind != 2) || b->bindings[index])
            return "invalid native binding";
        b->bindings[index] = address;
        b->binding_kinds[index] = kind;
    }
    b->segments = calloc(ns, sizeof(*b->segments));
    b->relocs = calloc(nr ? nr : 1, sizeof(*b->relocs));
    b->names = calloc(imports ? imports : 1, sizeof(*b->names));
    if (!b->segments || !b->relocs || !b->names) return "allocation failed";
    for (uint64_t i = 0; i < ns; ++i) {
        BootSegment *s = &b->segments[i];
        READ(f, s->address); READ(f, s->size); READ(f, s->flags);
        if (s->address > size || s->size > size - s->address || s->address % page_size || s->flags > 7) return "bad segment";
    }
    if (fread(b->names, 128, imports, f) != imports) return "truncated import names";
    for (uint64_t i = 0; i < imports; ++i)
        if (!memchr(b->names[i], 0, 128)) return "unterminated import name";
    for (uint64_t i = 0; i < nr; ++i) {
        BootReloc *r = &b->relocs[i];
        READ(f, r->target); READ(f, r->kind); READ(f, r->value); READ(f, r->addend);
        if (!boot_tables_mapped(b->segments, ns, r->target, 8) || r->kind > 2 || (r->kind && r->value >= imports) ||
            (r->kind != 2 && r->addend) || r->addend >= page_size) return "bad relocation";
    }
    for (uint64_t m = 0; m < b->module_count; ++m)
        if (!boot_tables_mapped(b->segments, ns, b->modules[m].init, 1) ||
            (b->modules[m].tls_module && !boot_tables_mapped(b->segments, ns, b->modules[m].tls_address, b->modules[m].tls_memsz)))
            return "unmapped module metadata";
    if (b->module_count && !boot_tables_mapped(b->segments, ns, b->procparam, 64)) return "unmapped procparam";
    for (uint64_t i = 0; i < imports; ++i) {
        if (!b->bindings[i]) continue;
        if (!boot_tables_mapped(b->segments, ns, b->bindings[i], 1)) return "unmapped native export";
        if (b->binding_kinds[i] == 1 && !boot_tables_executable(b, b->bindings[i])) return "native function is not executable";
    }
    return NULL;
}

void boot_tables_free(BootTables *b) {
    free(b->bindings); free(b->binding_kinds); free(b->segments); free(b->relocs); free(b->names);
    b->bindings = b->binding_kinds = NULL;
    b->segments = NULL;
    b->relocs = NULL;
    b->names = NULL;
}
