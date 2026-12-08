/* SPDX-License-Identifier: GPL-2.0-or-later
 * boot.bin (DCPBOOT1): the prepared eboot image's header and link tables, parsed and validated for the loader on
 * every platform. The image bytes that follow the tables are read by the caller. */
#ifndef DCP_BOOT_TABLES_H
#define DCP_BOOT_TABLES_H

#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BOOT_TABLES_MAX_MODULES 16

typedef struct { uint64_t address, size, flags; } BootSegment;
/* kind 0: image + value; 1: import function value; 2: import data value (+ addend within its page) */
typedef struct { uint64_t target, kind, value, addend; } BootReloc;
typedef struct { uint64_t base, size, init, tls_address, tls_memsz, tls_filesz, tls_module; } BootModule;

typedef struct {
    uint64_t size, entry, segment_count, reloc_count, import_count, capabilities;
    uint64_t procparam, main_tls[4], module_count, binding_count;
    BootModule modules[BOOT_TABLES_MAX_MODULES];
    uint64_t *bindings, *binding_kinds; /* per import: native export address and kind, 0 when none */
    BootSegment *segments;
    BootReloc *relocs;
    char (*names)[128];
} BootTables;

/* Magic and the six header fields. NULL on success, else the reason; `image` is zeroed first. */
const char *boot_tables_read_header(FILE *f, BootTables *image);
/* Everything after the header up to the image bytes, validated against `page_size`. NULL on success, else the reason;
 * on failure the tables read so far stay allocated for boot_tables_free. */
const char *boot_tables_read_tables(FILE *f, uint64_t page_size, BootTables *image);
int boot_tables_mapped(const BootSegment *segments, uint64_t count, uint64_t address, uint64_t bytes);
int boot_tables_executable(const BootTables *image, uint64_t address);
void boot_tables_free(BootTables *image);

#ifdef __cplusplus
}
#endif
#endif
