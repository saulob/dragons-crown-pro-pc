/* SPDX-License-Identifier: GPL-2.0-or-later
 * Import names: the NID table and the lookups every runtime module and the loader diagnostics share. */
#include "runtime.h"

#include <stdio.h>
#include <string.h>

static const struct { const char *nid, *symbol; } import_names[]={
#include "import_names.inc"
};

/* Imports are spelled NID#library by the boot image builder, the same for every game. libScePosix
 * exports libkernel's symbols with the same contracts, so both share the libkernel key. */
const char *runtime_import_canonical(const char *name, char out[128]) {
    const char *posix=strstr(name,"#libScePosix");
    if (!posix || posix[12] || posix-name>100) return name;
    snprintf(out,128,"%.*s#libkernel",(int)(posix-name),name);
    return out;
}
/* Symbol name for a scoped NID, or NULL when this eboot/libc never imports it. */
const char *runtime_symbol(const char *nid) {
    for (size_t i=0;i<sizeof(import_names)/sizeof(*import_names);++i)
        if (!strcmp(nid,import_names[i].nid)) return import_names[i].symbol;
    return NULL;
}
/* Same symbol name means same contract whether imported from libkernel or
 * libScePosix, so newer modules resolve by name through runtime_symbol. */
uintptr_t runtime_lookup(const RuntimeExport *table,size_t count,const char *nid) {
    const char *symbol=runtime_symbol(nid);
    if (!symbol) return 0;
    for (size_t i=0;i<count;++i) if (!strcmp(symbol,table[i].name)) return (uintptr_t)table[i].function;
    return 0;
}
const char *runtime_import_name(const char *name) {
    char canonical[128];
    const char *symbol=runtime_symbol(runtime_import_canonical(name,canonical));
    return symbol ? symbol : "name not resolved; see src/import_names.inc";
}
