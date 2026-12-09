/* runtime_file_overlay borrows its patch data: nothing is copied, so the caller's buffers stay the source of truth for
 * the life of the process. */
#include "runtime.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define make_dir(path) _mkdir(path)
#else
#define make_dir(path) mkdir(path, 0777)
#endif

static int checks, failures;
#define CHECK(condition) do { ++checks; if (!(condition)) { ++failures; printf("FAIL line %d: %s\n", __LINE__, #condition); } } while (0)

int runtime_savedata_protects(const char *host_path) {
    (void)host_path;
    return 0;
}
/* A read-write save mounted at /savedata0 from save_host; every change the runtime announces is counted. */
static char save_host[600];
static int changes_announced;
int runtime_savedata_before_change(const char *host_path) {
    const size_t n = strlen(save_host);
    if (!n || strncmp(host_path, save_host, n) || host_path[n] != '/' || !host_path[n + 1]) return 0;
    ++changes_announced;
    return 1;
}
int runtime_savedata_journaling(void) { return 0; }

static int32_t error_slot;
int32_t *runtime_errno(void) { return &error_slot; }
int32_t runtime_guest_errno(int host_errno) { return host_errno; }
uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *nid) {
    for (size_t i = 0; i < count; ++i)
        if (!strcmp(table[i].name, nid)) return (uintptr_t)table[i].function;
    return 0;
}
typedef ABI int64_t (*PathCall)(const char *);
typedef ABI int64_t (*RenameCall)(const char *, const char *);
typedef ABI int64_t (*TruncateCall)(const char *, int64_t);
typedef ABI int64_t (*PwriteCall)(int, const void *, uint64_t, int64_t);
static int64_t runtime_file_unlink(const char *path) { return ((PathCall)runtime_file_resolve("unlink"))(path); }
static int64_t runtime_file_rename(const char *from, const char *to) {
    return ((RenameCall)runtime_file_resolve("rename"))(from, to);
}
static int64_t runtime_file_truncate(const char *path, int64_t size) {
    return ((TruncateCall)runtime_file_resolve("truncate"))(path, size);
}
static int64_t runtime_file_pwrite(int fd, const void *data, uint64_t size, int64_t offset) {
    return ((PwriteCall)runtime_file_resolve("pwrite"))(fd, data, size, offset);
}

static void write_host_file(const char *path, const char *text) {
    FILE *file = fopen(path, "wb");
    if (file) {
        fwrite(text, 1, strlen(text), file);
        fclose(file);
    }
}

static struct { char guest[64]; uint64_t offset, size; int calls; } observed;
static void observe(const char *guest, uint64_t offset, uint64_t size) {
    snprintf(observed.guest, sizeof(observed.guest), "%s", guest);
    observed.offset = offset;
    observed.size = size;
    ++observed.calls;
}

/* The observer sees successful reads only and changes nothing about them, overlaid or not. */
static void test_read_observer(void) {
    unsigned char seen[32];
    const int plain = (int)runtime_file_open("/app0/plain.cpk", 0, 0);
    const int overlaid = (int)runtime_file_open("/app0/arch.cpk", 0, 0);
    CHECK(plain >= 0 && overlaid >= 0);

    CHECK(runtime_file_read(plain, seen, 4) == 4 && observed.calls == 0);
    CHECK(runtime_file_pread(plain, seen, 4, 8) == 4 && memcmp(seen, "89AB", 4) == 0 && observed.calls == 0);
    CHECK(runtime_file_lseek(plain, 0, SEEK_SET) == 0);

    runtime_file_set_read_observer(observe);
    CHECK(runtime_file_read(plain, seen, 4) == 4 && memcmp(seen, "0123", 4) == 0);
    CHECK(observed.calls == 1 && !strcmp(observed.guest, "/app0/plain.cpk") && observed.offset == 0 && observed.size == 4);
    CHECK(runtime_file_read(plain, seen, 4) == 4 && memcmp(seen, "4567", 4) == 0);
    CHECK(observed.calls == 2 && observed.offset == 4 && runtime_file_lseek(plain, 0, SEEK_CUR) == 8);

    CHECK(runtime_file_pread(plain, seen, 2, 12) == 2 && memcmp(seen, "CD", 2) == 0);
    CHECK(observed.calls == 3 && observed.offset == 12 && observed.size == 2 && runtime_file_lseek(plain, 0, SEEK_CUR) == 8);

    /* A short read at the end reports what came back. */
    CHECK(runtime_file_lseek(plain, 14, SEEK_SET) == 14 && runtime_file_read(plain, seen, 8) == 2);
    CHECK(observed.calls == 4 && observed.offset == 14 && observed.size == 2);

    const int quiet = observed.calls;
    CHECK(runtime_file_read(plain, seen, 8) == 0);
    CHECK(runtime_file_pread(plain, seen, 8, 100) == 0);
    CHECK(runtime_file_read(9999, seen, 8) < 0 && runtime_file_pread(9999, seen, 8, 0) < 0);
    CHECK(runtime_file_read(-1, seen, 8) < 0 && runtime_file_pread(plain, seen, 8, -1) < 0);
    CHECK(observed.calls == quiet);

    CHECK(runtime_file_read(overlaid, seen, 8) == 8 && memcmp(seen, "0123QQQQ", 8) == 0);
    CHECK(observed.calls == quiet + 1 && !strcmp(observed.guest, "/app0/arch.cpk") && observed.offset == 0 && observed.size == 8);
    CHECK(runtime_file_read(overlaid, seen, 8) == 8 && memcmp(seen, "QQQQCDEF", 8) == 0);
    CHECK(observed.calls == quiet + 2 && observed.offset == 8);
    CHECK(runtime_file_pread(overlaid, seen, 4, 20) == 4 && observed.calls == quiet + 3 && observed.offset == 20);
    CHECK(runtime_file_pread(overlaid, seen, 4, 200) == 0 && observed.calls == quiet + 3);

    runtime_file_set_read_observer(NULL);
    CHECK(runtime_file_pread(plain, seen, 4, 0) == 4 && runtime_file_pread(overlaid, seen, 4, 0) == 4);
    CHECK(observed.calls == quiet + 3);
    runtime_file_close(plain);
    runtime_file_close(overlaid);
}

static int64_t read_all(const char *guest, unsigned char *out, uint64_t size);
static int host_text(const char *path, char *out, size_t size) {
    FILE *file = fopen(path, "rb");
    if (!file) return -1;
    const size_t n = fread(out, 1, size - 1, file);
    fclose(file);
    out[n] = 0;
    return (int)n;
}
static int host_exists(const char *path) {
    struct stat st;
    return !stat(path, &st);
}

/* Save files are the host files themselves, as the guest file API defines them: a truncation is immediate (also to
 * nothing), every descriptor sees the other's writes, offsets are per descriptor, and closing changes nothing. */
static void test_save_writes_are_in_place(const char *root) {
    char save_file[700], text[64], parent[700];
    snprintf(save_host, sizeof(save_host), "%s/savedata/1/CUSA10454/SAVEDATA00", root);
    snprintf(parent, sizeof(parent), "%s/savedata", root); make_dir(parent);
    snprintf(parent, sizeof(parent), "%s/savedata/1", root); make_dir(parent);
    snprintf(parent, sizeof(parent), "%s/savedata/1/CUSA10454", root); make_dir(parent);
    make_dir(save_host);
    snprintf(save_file, sizeof(save_file), "%s/SAVE0.DAT", save_host);
    write_host_file(save_file, "OLD SAVE");
    CHECK(runtime_file_mount("/savedata0", save_host) == 0);
    CHECK(runtime_file_save_writes() == 0);

    changes_announced = 0;
    int fd = (int)runtime_file_open("/savedata0/SAVE0.DAT", 0x602, 0666);
    CHECK(fd >= 0 && runtime_file_save_writes() == 1 && changes_announced == 1);
    CHECK(host_text(save_file, text, sizeof(text)) == 0);
    CHECK(runtime_file_write(fd, "NEW", 3) == 3);
    const int reader = (int)runtime_file_open("/savedata0/SAVE0.DAT", 0, 0);
    unsigned char seen[16];
    CHECK(reader >= 0 && runtime_file_save_writes() == 1);
    CHECK(runtime_file_read(reader, seen, 16) == 3 && !memcmp(seen, "NEW", 3));
    CHECK(runtime_file_write(fd, " DATA", 5) == 5);
    CHECK(runtime_file_read(reader, seen, 16) == 5 && !memcmp(seen, " DATA", 5));
    CHECK(runtime_file_lseek(fd, 0, SEEK_SET) == 0 && runtime_file_read(fd, seen, 16) == 8 && !memcmp(seen, "NEW DATA", 8));
    CHECK(runtime_file_pwrite(fd, "W", 1, 0) == 1 && host_text(save_file, text, sizeof(text)) == 8 && !strcmp(text, "WEW DATA"));
    runtime_file_close(reader);
    CHECK(runtime_file_close(fd) == 0 && runtime_file_save_writes() == 0);
    CHECK(host_text(save_file, text, sizeof(text)) == 8 && !strcmp(text, "WEW DATA"));

    /* A truncating open closed without writing leaves an empty file, as on the console. */
    fd = (int)runtime_file_open("/savedata0/SAVE0.DAT", 0x602, 0666);
    CHECK(fd >= 0 && runtime_file_close(fd) == 0);
    CHECK(host_text(save_file, text, sizeof(text)) == 0);
    write_host_file(save_file, "PART");

    /* The guest flags keep their meaning: truncating a missing file needs O_CREAT, O_EXCL refuses an existing one. */
    CHECK(runtime_file_open("/savedata0/MISSING.DAT", 0x402, 0666) == -ENOENT);
    CHECK(runtime_file_open("/savedata0/SAVE0.DAT", 0xE02, 0666) == -EEXIST);
    fd = (int)runtime_file_open("/savedata0/NEW.DAT", 0x602, 0666);
    CHECK(fd >= 0 && runtime_file_write(fd, "FRESH", 5) == 5 && runtime_file_close(fd) == 0);
    snprintf(parent, sizeof(parent), "%s/NEW.DAT", save_host);
    CHECK(host_text(parent, text, sizeof(text)) == 5 && !strcmp(text, "FRESH"));

    /* In-place writes without truncation, and an append. */
    fd = (int)runtime_file_open("/savedata0/SAVE0.DAT", 0x2, 0);
    CHECK(fd >= 0 && runtime_file_save_writes() == 1);
    CHECK(runtime_file_write(fd, "WH", 2) == 2 && runtime_file_close(fd) == 0 && runtime_file_save_writes() == 0);
    CHECK(host_text(save_file, text, sizeof(text)) == 4 && !strcmp(text, "WHRT"));
    fd = (int)runtime_file_open("/savedata0/SAVE0.DAT", 0xA, 0);
    CHECK(fd >= 0 && runtime_file_write(fd, "!", 1) == 1 && runtime_file_close(fd) == 0);
    CHECK(host_text(save_file, text, sizeof(text)) == 5 && !strcmp(text, "WHRT!"));

    /* Reads are not changes; removing, renaming and truncating by path are announced first. */
    changes_announced = 0;
    fd = (int)runtime_file_open("/savedata0/SAVE0.DAT", 0, 0);
    CHECK(fd >= 0 && runtime_file_save_writes() == 0 && runtime_file_close(fd) == 0 && changes_announced == 0);
    CHECK(runtime_file_rename("/savedata0/NEW.DAT", "/savedata0/MOVED.DAT") == 0 && changes_announced == 2);
    CHECK(runtime_file_truncate("/savedata0/MOVED.DAT", 2) == 0 && changes_announced == 3);
    CHECK(runtime_file_unlink("/savedata0/MOVED.DAT") == 0 && changes_announced == 4);
    fd = (int)runtime_file_open("/data/plain.bin", 0x602, 0666);
    CHECK(fd >= 0 && runtime_file_save_writes() == 0 && runtime_file_close(fd) == 0);

    /* A restarted worker: the mount comes back and reads what was last written. */
    runtime_file_unmount("/savedata0");
    CHECK(runtime_file_open("/savedata0/SAVE0.DAT", 0, 0) < 0);
    CHECK(runtime_file_mount("/savedata0", save_host) == 0);
    CHECK(read_all("/savedata0/SAVE0.DAT", seen, 16) == 5 && !memcmp(seen, "WHRT!", 5));
    runtime_file_unmount("/savedata0");
    save_host[0] = 0;
}

static int64_t read_all(const char *guest, unsigned char *out, uint64_t size) {
    const int64_t fd = runtime_file_open(guest, 0, 0);
    if (fd < 0) return fd;
    memset(out, 0xEE, size);
    const int64_t got = runtime_file_read((int)fd, out, size);
    runtime_file_close((int)fd);
    return got;
}

int main(void) {
    char app0[512], user[512], host[600];
    snprintf(app0, sizeof(app0), "%s/overlay-tests", DCP_OVERLAY_TEST_ROOT);
    snprintf(user, sizeof(user), "%s/user", app0);
    make_dir(DCP_OVERLAY_TEST_ROOT);
    make_dir(app0);
    make_dir(user);
    snprintf(host, sizeof(host), "%s/arch.cpk", app0);
    write_host_file(host, "0123456789ABCDEF");
    snprintf(host, sizeof(host), "%s/other.cpk", app0);
    write_host_file(host, "0123456789ABCDEF");
    snprintf(host, sizeof(host), "%s/plain.cpk", app0);
    write_host_file(host, "0123456789ABCDEF");
    runtime_file_configure(app0, user);

    unsigned char *patch = malloc(8);
    memset(patch, 'P', 8);
    const RuntimeFilePatch one = {4, 8, patch};
    CHECK(runtime_file_overlay("/app0/arch.cpk", 32, &one, 1) == 0);

    unsigned char seen[40];
    CHECK(read_all("/app0/arch.cpk", seen, 32) == 32);
    CHECK(memcmp(seen, "0123PPPPPPPPCDEF", 16) == 0);
    for (int i = 16; i < 32; ++i) CHECK(seen[i] == 0);

    memset(patch, 'Q', 8);
    CHECK(read_all("/app0/arch.cpk", seen, 32) == 32);
    CHECK(memcmp(seen, "0123QQQQQQQQCDEF", 16) == 0);

    const int64_t fd = runtime_file_open("/app0/arch.cpk", 0, 0);
    CHECK(fd >= 0);
    CHECK(runtime_file_pread((int)fd, seen, 8, 2) == 8 && memcmp(seen, "23QQQQQQ", 8) == 0);
    runtime_file_close((int)fd);
    CHECK(read_all("/app0/arch.cpk", seen, 32) == 32 && memcmp(seen, "0123QQQQQQQQCDEF", 16) == 0);

    CHECK(runtime_file_overlay("/app0/arch.cpk", 32, &one, 1) == -1);
    CHECK(runtime_file_overlay("/APP0/ARCH.CPK", 32, &one, 1) == -1);
    CHECK(read_all("/app0/arch.cpk", seen, 32) == 32 && memcmp(seen, "0123QQQQQQQQCDEF", 16) == 0);

    /* A patch's data swapped after registration: later reads see the new bytes; only an exact patch can be swapped. */
    unsigned char *swapped = malloc(8);
    memset(swapped, 'R', 8);
    CHECK(runtime_file_overlay_replace("/app0/arch.cpk", 4, 8, swapped) == 0);
    CHECK(read_all("/app0/arch.cpk", seen, 32) == 32 && memcmp(seen, "0123RRRRRRRRCDEF", 16) == 0);
    CHECK(runtime_file_overlay_replace("/APP0/ARCH.CPK", 4, 8, patch) == 0);
    CHECK(read_all("/app0/arch.cpk", seen, 32) == 32 && memcmp(seen, "0123QQQQQQQQCDEF", 16) == 0);
    CHECK(runtime_file_overlay_replace("/app0/arch.cpk", 4, 7, swapped) == -1);
    CHECK(runtime_file_overlay_replace("/app0/arch.cpk", 5, 8, swapped) == -1);
    CHECK(runtime_file_overlay_replace("/app0/plain.cpk", 4, 8, swapped) == -1);
    CHECK(runtime_file_overlay_replace("/app0/arch.cpk", 4, 8, NULL) == -1);
    CHECK(read_all("/app0/arch.cpk", seen, 32) == 32 && memcmp(seen, "0123QQQQQQQQCDEF", 16) == 0);
    free(swapped);

    const RuntimeFilePatch outside = {30, 8, patch};
    CHECK(runtime_file_overlay("/app0/other.cpk", 32, &outside, 1) == -1);
    CHECK(read_all("/app0/other.cpk", seen, 32) == 16 && memcmp(seen, "0123456789ABCDEF", 16) == 0);

    CHECK(runtime_file_overlay("/app0/other.cpk", 32, NULL, 0) == 0);
    CHECK(read_all("/app0/other.cpk", seen, 32) == 32 && memcmp(seen, "0123456789ABCDEF", 16) == 0);
    CHECK(runtime_file_overlay("/app0/third.cpk", 8, NULL, 0) == 0);
    CHECK(runtime_file_overlay("/app0/fourth.cpk", 8, NULL, 0) == 0);
    CHECK(runtime_file_overlay("/app0/fifth.cpk", 8, NULL, 0) == -1);

    test_read_observer();
    test_save_writes_are_in_place(app0);

    /* A later layer grows the overlay: its patches come after the registered ones and win where they overlap. */
    uint64_t described = 0;
    RuntimeFilePatch registered[4];
    CHECK(runtime_file_overlay_describe("/app0/arch.cpk", &described, registered, 4) == 1 && described == 32);
    CHECK(registered[0].offset == 4 && registered[0].size == 8);
    CHECK(runtime_file_overlay_describe("/app0/plain.cpk", &described, registered, 4) == 0 && described == 0);
    unsigned char *tail = malloc(8), *header = malloc(2);
    memset(tail, 'T', 8);
    memset(header, 'H', 2);
    const RuntimeFilePatch layer[2] = {{32, 8, tail}, {4, 2, header}};
    CHECK(runtime_file_overlay_extend("/app0/arch.cpk", 16, layer, 2) == -1);
    CHECK(runtime_file_overlay_extend("/app0/plain.cpk", 48, layer, 2) == -1);
    const RuntimeFilePatch past_end = {44, 8, tail};
    CHECK(runtime_file_overlay_extend("/app0/arch.cpk", 48, &past_end, 1) == -1);
    CHECK(runtime_file_overlay_describe("/app0/arch.cpk", &described, registered, 4) == 1 && described == 32);
    CHECK(runtime_file_overlay_extend("/app0/arch.cpk", 48, layer, 2) == 0);
    CHECK(runtime_file_overlay_describe("/app0/arch.cpk", &described, registered, 4) == 3 && described == 48);
    CHECK(read_all("/app0/arch.cpk", seen, 40) == 40 && memcmp(seen, "0123HHQQQQQQCDEF", 16) == 0);
    CHECK(memcmp(seen + 32, "TTTTTTTT", 8) == 0);
    CHECK(runtime_file_overlay_replace("/app0/arch.cpk", 32, 8, patch) == 0);
    CHECK(read_all("/app0/arch.cpk", seen, 40) == 40 && memcmp(seen + 32, "QQQQQQQQ", 8) == 0);
    free(tail);
    free(header);

    printf("runtime overlay tests: %d checks, %d failures\n", checks, failures);
    free(patch);
    return failures ? 1 : 0;
}
