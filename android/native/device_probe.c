/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "device_probe.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <sys/statvfs.h>
#include <sys/sysinfo.h>
#include <sys/system_properties.h>
#include <sys/utsname.h>
#include <unistd.h>
#if defined(__aarch64__)
#include <asm/hwcap.h>
#ifndef HWCAP2_MTE
#define HWCAP2_MTE (1 << 18)
#endif
#ifndef HWCAP2_AFP
#define HWCAP2_AFP (1 << 20)
#endif
#ifndef HWCAP2_RPRES
#define HWCAP2_RPRES (1 << 21)
#endif
#endif

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif
#ifndef MREMAP_DONTUNMAP
#define MREMAP_DONTUNMAP 4
#endif

/* The PS4 user range the runtime reserves (src/runtime_memory.c). */
#define PS4_USER_MIN UINT64_C(0x1000000000)
#define PS4_USER_MAX UINT64_C(0xfc00000000)
#define PROBE_CHUNK UINT64_C(0x100000000)

enum { PROBE_MAPPED, PROBE_OCCUPIED, PROBE_MISSING, PROBE_INCONCLUSIVE };

/* Reserves [address, address + size) only if nothing is mapped there, then releases it. Never replaces a mapping. */
static int probe_range(uint64_t address, uint64_t size) {
    void *want = (void *)(uintptr_t)address;
    void *p = mmap(want, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
    if (p == MAP_FAILED) return errno == EEXIST ? PROBE_OCCUPIED : PROBE_MISSING;
    munmap(p, size);
    return p == want ? PROBE_MAPPED : PROBE_INCONCLUSIVE;
}

static int noreplace_supported(long page) {
    void *mine = mmap(NULL, (size_t)page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mine == MAP_FAILED) return 0;
    void *p = mmap(mine, (size_t)page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    const int supported = p == MAP_FAILED && errno == EEXIST;
    if (p != MAP_FAILED) munmap(p, (size_t)page);
    munmap(mine, (size_t)page);
    return supported;
}

static int dontunmap_supported(long page) {
    void *p = mmap(NULL, (size_t)page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return 0;
    void *q = mremap(p, (size_t)page, (size_t)page, MREMAP_MAYMOVE | MREMAP_DONTUNMAP, NULL);
    const int supported = q != MAP_FAILED;
    if (supported) munmap(q, (size_t)page);
    munmap(p, (size_t)page);
    return supported;
}

void dcp_device_probe(DcpDeviceFacts *facts) {
    memset(facts, 0, sizeof(*facts));
    facts->page_size = sysconf(_SC_PAGESIZE);
    facts->hwcap = getauxval(AT_HWCAP);
    facts->hwcap2 = getauxval(AT_HWCAP2);
    facts->noreplace_supported = noreplace_supported(facts->page_size);
    facts->dontunmap_supported = dontunmap_supported(facts->page_size);
    if (!facts->noreplace_supported) return;
    for (unsigned bits = 48; bits >= 36; --bits) {
        const int r = probe_range((UINT64_C(1) << bits) - PROBE_CHUNK / 4096, (uint64_t)facts->page_size);
        if (r == PROBE_MAPPED || r == PROBE_OCCUPIED) {
            facts->va_bits = bits;
            break;
        }
    }
    for (uint64_t a = PS4_USER_MIN; a < PS4_USER_MAX; a += PROBE_CHUNK) {
        switch (probe_range(a, PROBE_CHUNK)) {
        case PROBE_MAPPED: facts->ps4_range_mapped += PROBE_CHUNK; break;
        case PROBE_OCCUPIED: facts->ps4_range_occupied += PROBE_CHUNK; break;
        default: facts->ps4_range_missing += PROBE_CHUNK; break;
        }
    }
}

typedef struct {
    char *out;
    size_t size, used;
} Text;

__attribute__((format(printf, 2, 3))) static void put(Text *t, const char *fmt, ...) {
    if (t->used >= t->size) return;
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(t->out + t->used, t->size - t->used, fmt, ap);
    va_end(ap);
    if (n > 0) t->used += (size_t)n < t->size - t->used ? (size_t)n : t->size - t->used - 1;
}

static void cpuinfo(Text *t) {
    FILE *f = fopen("/proc/cpuinfo", "r");
    if (!f) return;
    char line[256], seen[1024] = "";
    int processors = 0;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\n")] = 0;
        if (!strncmp(line, "processor", 9)) ++processors;
        if (!strncmp(line, "Hardware", 8)) put(t, "cpuinfo hardware: %s\n", strchr(line, ':') ? strchr(line, ':') + 2 : line);
        if (!strncmp(line, "CPU part", 8) || !strncmp(line, "CPU implementer", 15)) {
            const char *v = strchr(line, ':');
            if (v && !strstr(seen, v) && strlen(seen) + strlen(v) + 2 < sizeof(seen)) {
                strcat(seen, v + 1);
                strcat(seen, " ");
            }
        }
    }
    fclose(f);
    put(t, "cpu cores: %d (sysconf online %ld)\n", processors, sysconf(_SC_NPROCESSORS_ONLN));
    if (seen[0]) put(t, "cpu implementer/part ids: %s\n", seen);
}

static void meminfo(Text *t) {
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, "MemTotal:", 9) || !strncmp(line, "MemAvailable:", 13) || !strncmp(line, "SwapTotal:", 10))
            put(t, "memory %s", line);
    }
    fclose(f);
}

static void cpu_features(Text *t, const DcpDeviceFacts *f) {
#if defined(__aarch64__)
    static const struct { uint64_t bit; int cap2; const char *name; } caps[] = {
        {HWCAP_ASIMD, 0, "asimd"},   {HWCAP_ATOMICS, 0, "lse-atomics"}, {HWCAP_CRC32, 0, "crc32"},
        {HWCAP_AES, 0, "aes"},       {HWCAP_SHA2, 0, "sha2"},           {HWCAP_FPHP, 0, "fp16"},
        {HWCAP_LRCPC, 0, "rcpc"},    {HWCAP_ILRCPC, 0, "rcpc2"},        {HWCAP_USCAT, 0, "lse2"},
        {HWCAP_FLAGM, 0, "flagm"},   {HWCAP_DCPOP, 0, "dcpop"},         {HWCAP_SVE, 0, "sve"},
        {HWCAP_PACA, 0, "pauth"},    {HWCAP2_SVE2, 1, "sve2"},          {HWCAP2_FLAGM2, 1, "flagm2"},
        {HWCAP2_FRINT, 1, "frint"},  {HWCAP2_MTE, 1, "mte"},            {HWCAP2_AFP, 1, "afp"},
        {HWCAP2_RPRES, 1, "rpres"},
    };
    put(t, "cpu features:");
    for (size_t i = 0; i < sizeof(caps) / sizeof(caps[0]); ++i)
        if ((caps[i].cap2 ? f->hwcap2 : f->hwcap) & caps[i].bit) put(t, " %s", caps[i].name);
    put(t, "\n");
    put(t, "lse atomics: %s\n", (f->hwcap & HWCAP_ATOMICS) ? "yes" : "NO (FEXCore falls back to slower exclusive loops)");
#else
    put(t, "cpu features: hwcap %#llx hwcap2 %#llx (not an ARM64 process)\n", (unsigned long long)f->hwcap,
        (unsigned long long)f->hwcap2);
#endif
}

size_t dcp_device_report(const DcpDeviceFacts *f, const char *storage_dir, char *out, size_t size) {
    Text t = {out, size, 0};
    if (size) out[0] = 0;
    struct utsname u;
    if (uname(&u) == 0) put(&t, "kernel: %s %s (%s)\n", u.sysname, u.release, u.machine);
#if defined(__aarch64__)
    put(&t, "process abi: arm64-v8a\n");
#elif defined(__x86_64__)
    put(&t, "process abi: x86_64 (development package: native x86-64 guest backend, no FEXCore)\n");
#else
    put(&t, "process abi: unsupported\n");
#endif
    char bridge[PROP_VALUE_MAX] = "";
    __system_property_get("ro.dalvik.vm.native.bridge", bridge);
    put(&t, "native bridge property: %s\n", bridge[0] && strcmp(bridge, "0") ? bridge : "none");
    cpuinfo(&t);
    cpu_features(&t, f);
    meminfo(&t);
    struct sysinfo si;
    if (sysinfo(&si) == 0)
        put(&t, "memory free (sysinfo): %llu MiB of %llu MiB\n",
            (unsigned long long)si.freeram * si.mem_unit >> 20, (unsigned long long)si.totalram * si.mem_unit >> 20);
    struct statvfs sv;
    if (storage_dir && statvfs(storage_dir, &sv) == 0)
        put(&t, "private storage free: %llu MiB of %llu MiB\n", (unsigned long long)sv.f_bavail * sv.f_frsize >> 20,
            (unsigned long long)sv.f_blocks * sv.f_frsize >> 20);

    put(&t, "page size: %ld bytes%s\n", f->page_size,
        f->page_size == 4096 ? "" : " (16 KiB kernel: FEXCore needs 4 KiB pages)");
    put(&t, "mremap DONTUNMAP: %s\n", f->dontunmap_supported ? "yes" : "no");
    put(&t, "MAP_FIXED_NOREPLACE: %s\n", f->noreplace_supported ? "yes" : "no (address probes inconclusive)");
    if (f->noreplace_supported) {
        put(&t, "user address width: %u bits%s\n", f->va_bits,
            f->va_bits >= 40 ? "" : " (39-bit kernel: the PS4 user range ends above 512 GiB)");
        put(&t, "PS4 user range 0x1000000000-0xfc00000000: %llu GiB reservable, %llu GiB in use, %llu GiB missing\n",
            (unsigned long long)(f->ps4_range_mapped >> 30), (unsigned long long)(f->ps4_range_occupied >> 30),
            (unsigned long long)(f->ps4_range_missing >> 30));
    }

    int blockers = 0;
    put(&t, "blockers:");
#if defined(__x86_64__)
    put(&t, "\n  - x86-64 development package: diagnostics and synthetic tests only; the game target is ARM64 + FEXCore");
    ++blockers;
#elif !defined(__aarch64__)
    put(&t, "\n  - this process is neither ARM64 nor x86-64: no guest CPU backend exists for it");
    ++blockers;
#endif
    if (f->page_size != 4096) {
        put(&t, "\n  - %ld-byte pages: FEXCore runs only on 4 KiB-page kernels (APK 16 KiB alignment is a separate,"
                " satisfied requirement)", f->page_size);
        ++blockers;
    }
    if (!f->noreplace_supported) {
        put(&t, "\n  - the kernel ignores MAP_FIXED_NOREPLACE: guest ranges cannot be reserved safely");
        ++blockers;
    } else if (f->ps4_range_missing) {
        put(&t, "\n  - %llu GiB of the PS4 user range do not exist in this process: the runtime reserves at most"
                " the lowest %llu GiB here (guest placement is first-fit from 0x1000000000); unvalidated with the game on a"
                " narrower address space", (unsigned long long)(f->ps4_range_missing >> 30),
            (unsigned long long)(f->ps4_range_mapped >> 30));
        ++blockers;
    }
    put(&t, blockers ? "\n" : " none found by the native probe\n");
    return t.used;
}
