/* SPDX-License-Identifier: GPL-2.0-or-later
 * Host facts that decide whether the PS4 runtime can run in this process. */
#ifndef DCP_ANDROID_DEVICE_PROBE_H
#define DCP_ANDROID_DEVICE_PROBE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    long page_size;
    unsigned va_bits;            /* highest probed user address width that accepts a mapping */
    uint64_t ps4_range_mapped;   /* bytes of 0x10_0000_0000..0xFC_0000_0000 reserved by the probe, then released */
    uint64_t ps4_range_occupied; /* bytes already in use by this process (fine: exists, but not free) */
    uint64_t ps4_range_missing;  /* bytes the kernel refused as out of range */
    int noreplace_supported;     /* MAP_FIXED_NOREPLACE honoured (0: hint-only kernel, probes are inconclusive) */
    int dontunmap_supported;     /* mremap(MREMAP_DONTUNMAP) */
    uint64_t hwcap, hwcap2;
} DcpDeviceFacts;

/* Collects the facts; every probe mapping is released before returning. */
void dcp_device_probe(DcpDeviceFacts *facts);
/* Appends "key: value" lines (CPU, memory, storage at `storage_dir`, address space, blockers) to `out`. */
size_t dcp_device_report(const DcpDeviceFacts *facts, const char *storage_dir, char *out, size_t size);

#ifdef __cplusplus
}
#endif
#endif
