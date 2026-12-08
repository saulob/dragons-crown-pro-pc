/* SPDX-License-Identifier: GPL-2.0-or-later
 * The loader's steps up to the game's entry point (src/loader.c), on the installed build's boot image, with the desktop
 * parser and memory manager. Guest code never runs: the report ends where the loader would call the entry point. */
#define _GNU_SOURCE
#include "game_import.h"

#include "boot_tables.h"
#include "runtime.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define USER_MIN UINT64_C(0x1000000000)
#define LOW_MIN UINT64_C(0x0800000000)

typedef struct {
    char *buf;
    size_t size, used;
} Out;

static void say(Out *o, const char *format, ...) {
    if (o->used + 1 >= o->size) return;
    va_list args;
    va_start(args, format);
    const int n = vsnprintf(o->buf + o->used, o->size - o->used, format, args);
    va_end(args);
    if (n < 0) return;
    o->used = (size_t)n >= o->size - o->used ? o->size - 1 : o->used + (size_t)n;
}

static int protect(void *p, size_t size, unsigned flags) {
    const int mode = ((flags & 4) ? PROT_READ : 0) | ((flags & 2) ? PROT_WRITE : 0) | ((flags & 1) ? PROT_EXEC : 0);
    return mprotect(p, size, mode);
}

/* Imports by library (the part after '#'), counting those with a known symbol name. */
typedef struct { char library[48]; unsigned total, named; } LibraryCount;

static void count_imports(Out *o, const BootTables *b, const unsigned char *referenced) {
    LibraryCount libraries[48];
    unsigned library_count = 0, named = 0, used = 0;
    for (uint64_t i = 0; i < b->import_count; ++i) {
        if (!referenced[i]) continue;
        ++used;
        char canonical[128];
        const int known = runtime_symbol(runtime_import_canonical(b->names[i], canonical)) != NULL;
        named += known;
        const char *hash = strchr(b->names[i], '#');
        const char *library = hash ? hash + 1 : "?";
        unsigned at = 0;
        while (at < library_count && strcmp(libraries[at].library, library)) ++at;
        if (at == library_count && library_count < sizeof(libraries) / sizeof(*libraries)) {
            snprintf(libraries[at].library, sizeof(libraries[at].library), "%s", library);
            libraries[at].total = libraries[at].named = 0;
            ++library_count;
        }
        if (at < library_count) {
            ++libraries[at].total;
            libraries[at].named += known;
        }
    }
    say(o, "imports: %u referenced by relocations, %u with a known symbol name (src/import_names.inc)\n", used, named);
    for (unsigned i = 0; i < library_count; ++i)
        say(o, "  %-28s %4u imports, %4u named\n", libraries[i].library, libraries[i].total, libraries[i].named);
}

int dcp_game_load_check(const char *game_dir, char *report, size_t report_size) {
    static char discard[1];
    Out out = {report && report_size ? report : discard, report && report_size ? report_size : 1, 0};
    Out *o = &out;
    o->buf[0] = 0;

    char check[4096];
    const DcpGameState state = dcp_game_check(game_dir, check, sizeof(check));
    say(o, "%s", check);
    if (state != DCP_GAME_TARGET && state != DCP_GAME_OTHER_BUILD) {
        say(o, "STOP: no valid supported build is installed\n");
        return -1;
    }
    char image_dir[4096], path[4200];
    if (dcp_game_active_image(game_dir, image_dir, sizeof(image_dir))) {
        say(o, "STOP: no active boot image\n");
        return -1;
    }
    snprintf(path, sizeof(path), "%s/boot.bin", image_dir);
    FILE *f = fopen(path, "rb");
    if (!f) {
        say(o, "STOP: cannot open boot.bin\n");
        return -1;
    }
    const uint64_t page_size = (uint64_t)sysconf(_SC_PAGESIZE);
    BootTables b;
    const char *error = boot_tables_read_header(f, &b);
    if (!error) error = boot_tables_read_tables(f, page_size, &b);
    if (error) {
        say(o, "STOP: boot.bin: %s (host page %" PRIu64 " bytes)\n", error, page_size);
        fclose(f);
        boot_tables_free(&b);
        return -1;
    }
    say(o, "parse: %" PRIu64 " segments, %" PRIu64 " modules, %" PRIu64 " imports, %" PRIu64 " relocations, %" PRIu64
           " native bindings, capabilities 0x%" PRIx64 "; every table validated as the loader does\n",
        b.segment_count, b.module_count, b.import_count, b.reloc_count, b.binding_count, b.capabilities);

    runtime_memory_reserve();
    const uint64_t top = runtime_memory_user_top();
    const int prepared = runtime_memory_prepare();
    say(o, "guest memory: 0x%" PRIx64 "-0x%" PRIx64 " reserved (%" PRIu64 " GiB of %" PRIu64 "), pool %s\n", USER_MIN,
        top, (top - USER_MIN) >> 30, (UINT64_C(0xfc00000000) - USER_MIN) >> 30, prepared ? "FAILED" : "ready");

    const size_t image_bytes = (size_t)((b.size + page_size - 1) & ~(page_size - 1));
    unsigned char *image = prepared ? NULL : runtime_low_map(image_bytes, PROT_READ | PROT_WRITE);
    int result = -1;
    if (!image) {
        say(o, "STOP: %s\n", prepared ? "guest memory pool unavailable" : "no host memory below the guest range for the image");
        goto done;
    }
    if (fread(image, 1, (size_t)b.size, f) != b.size || fgetc(f) != EOF) {
        say(o, "STOP: incorrect memory image size\n");
        goto done;
    }
    say(o, "image: %" PRIu64 " bytes at %p (40-bit: %s)\n", b.size, (void *)image,
        (uintptr_t)image + image_bytes <= (UINT64_C(1) << 40) && (uintptr_t)image >= LOW_MIN ? "yes" : "NO");

    unsigned char *referenced = calloc(b.import_count ? b.import_count : 1, 1);
    if (!referenced) {
        say(o, "STOP: allocation failed\n");
        goto done;
    }
    uint64_t internal = 0, function_imports = 0, data_imports = 0, native = 0;
    for (uint64_t i = 0; i < b.reloc_count; ++i) {
        const BootReloc *r = &b.relocs[i];
        if (r->kind == 0) {
            const uint64_t value = (uint64_t)(uintptr_t)image + r->value;
            memcpy(image + r->target, &value, 8);
            ++internal;
            continue;
        }
        referenced[r->value] = 1;
        if (r->kind == 1) ++function_imports;
        else ++data_imports;
        if ((b.capabilities & 1) && b.bindings[r->value]) ++native;
    }
    say(o, "relocations: %" PRIu64 " image-relative applied; %" PRIu64 " function and %" PRIu64
           " data import slots left unresolved (%" PRIu64 " have a native libc binding in the image)\n",
        internal, function_imports, data_imports, native);
    count_imports(o, &b, referenced);
    free(referenced);

    int mapped = 1, entry_executable = 0, inits_executable = 1;
    for (uint64_t i = 0; i < b.segment_count; ++i) {
        const BootSegment *s = &b.segments[i];
        if (protect(image + s->address, (size_t)((s->size + page_size - 1) & ~(page_size - 1)), (unsigned)s->flags))
            mapped = 0;
    }
    entry_executable = boot_tables_executable(&b, b.entry);
    for (uint64_t m = 0; m < b.module_count; ++m) inits_executable &= boot_tables_executable(&b, b.modules[m].init);
    say(o, "segments: %s; entry +0x%" PRIx64 " %s; %" PRIu64 " module init(s) %s\n",
        mapped ? "protections applied" : "mprotect FAILED", b.entry, entry_executable ? "executable" : "NOT executable",
        b.module_count, inits_executable ? "executable" : "NOT all executable");
    say(o, "TLS: eboot block %" PRIu64 " bytes (%" PRIu64 " initialized), alignment %" PRIu64 "\n", b.main_tls[2],
        b.main_tls[1], b.main_tls[3]);

    void *stack = runtime_stack_acquire(UINT64_C(1) << 20);
    say(o, "stack: 1 MiB guest stack %s%p\n", stack ? "at " : "UNAVAILABLE ", stack);
    if (stack) runtime_stack_release(stack, UINT64_C(1) << 20);

    say(o, "not run: the entry point (Loader check stops before execution; use \"Boot game\" to bind HLE veneers and\n"
           "  execute the linked modules and real entry point through FEXCore).\n");
    result = mapped && entry_executable && inits_executable && stack ? 0 : -1;
    say(o, "loader check: %s\n", result ? "FAILED" : "image loaded and linked up to the entry point (not executed)");
    munmap(image, image_bytes);
done:
    fclose(f);
    boot_tables_free(&b);
    return result;
}
