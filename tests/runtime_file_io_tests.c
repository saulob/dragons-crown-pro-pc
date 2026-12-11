/* The guest file layer at the offsets and with the concurrency of the game's archive reads: entries past 4 GiB (the
 * Japanese DRACRO.CPK keeps stage/Interface.ftx at 0x120d5b800), an archive served shorter than its host file, and
 * read, pread and lseek on one descriptor from several threads. */
#include "runtime.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#include <winioctl.h>
#define make_dir(path) _mkdir(path)
#else
#include <fcntl.h>
#include <unistd.h>
#define make_dir(path) mkdir(path, 0777)
#endif

static int checks, failures;
#define CHECK(condition) do { ++checks; if (!(condition)) { ++failures; printf("FAIL line %d: %s\n", __LINE__, #condition); } } while (0)

int runtime_savedata_protects(const char *host_path) { (void)host_path; return 0; }
int runtime_savedata_before_change(const char *host_path) { (void)host_path; return 0; }
int runtime_savedata_journaling(void) { return 0; }
static int32_t error_slot;
int32_t *runtime_errno(void) { return &error_slot; }
int32_t runtime_guest_errno(int host_errno) { return host_errno; }
uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *nid) {
    for (size_t i = 0; i < count; ++i)
        if (!strcmp(table[i].name, nid)) return (uintptr_t)table[i].function;
    return 0;
}

#define INTERFACE_FTX UINT64_C(0x120d5b800)
#define FOUR_GIB UINT64_C(0x100000000)
#define BIG_SIZE (INTERFACE_FTX + UINT64_C(0x10000))
#define RECORD 16
#define RECORDS 4096

/* A file of `size` bytes that takes no disk space: only the bytes written later are stored. */
static int make_sparse(const char *path, uint64_t size) {
#ifdef _WIN32
    HANDLE h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD returned = 0;
    LARGE_INTEGER end;
    end.QuadPart = (LONGLONG)size;
    const int ok = DeviceIoControl(h, FSCTL_SET_SPARSE, NULL, 0, NULL, 0, &returned, NULL) &&
                   SetFilePointerEx(h, end, NULL, FILE_BEGIN) && SetEndOfFile(h);
    CloseHandle(h);
    return ok;
#else
    const int fd = open(path, O_CREAT | O_TRUNC | O_WRONLY, 0644);
    if (fd < 0) return 0;
    const int ok = !ftruncate(fd, (off_t)size);
    close(fd);
    return ok;
#endif
}

static int write_at(const char *path, uint64_t offset, const void *data, size_t size) {
    FILE *file = fopen(path, "r+b");
    if (!file) return 0;
#ifdef _WIN32
    const int seeked = !_fseeki64(file, (long long)offset, SEEK_SET);
#else
    const int seeked = !fseeko(file, (off_t)offset, SEEK_SET);
#endif
    const int ok = seeked && fwrite(data, 1, size, file) == size;
    fclose(file);
    return ok;
}

static struct { uint64_t offset, size; int calls; } observed;
static void observe(const char *guest, uint64_t offset, uint64_t size) {
    (void)guest;
    observed.offset = offset;
    observed.size = size;
    ++observed.calls;
}

/* Offsets past 4 GiB reach the host whole, through read, pread, lseek and the read observer, overlaid or not. */
static void test_offsets_past_4gib(const char *app0) {
    char big[700];
    snprintf(big, sizeof(big), "%s/big.cpk", app0);
    if (!make_sparse(big, BIG_SIZE)) {
        printf("FAIL: cannot create the sparse file %s; the offsets past 4 GiB were not tested\n", big);
        ++failures;
        return;
    }
    static const unsigned char entry[16] = {'C', 'R', 'I', 'L', 'A', 'Y', 'L', 'A', 1, 2, 3, 4, 5, 6, 7, 8};
    static const unsigned char straddle[16] = {'L', 'O', 'W', '-', 'H', 'A', 'L', 'F', 'H', 'I', 'G', 'H', 'H', 'A', 'L', 'F'};
    CHECK(write_at(big, INTERFACE_FTX, entry, sizeof(entry)));
    CHECK(write_at(big, FOUR_GIB - 8, straddle, sizeof(straddle)));

    unsigned char seen[32];
    const int fd = (int)runtime_file_open("/app0/big.cpk", 0, 0);
    CHECK(fd >= 0);
    runtime_file_set_read_observer(observe);
    CHECK(runtime_file_pread(fd, seen, 16, (int64_t)INTERFACE_FTX) == 16 && !memcmp(seen, entry, 16));
    CHECK(observed.offset == INTERFACE_FTX && observed.size == 16);
    CHECK(runtime_file_pread(fd, seen, 16, (int64_t)(FOUR_GIB - 8)) == 16 && !memcmp(seen, straddle, 16));
    CHECK(runtime_file_lseek(fd, 0, SEEK_CUR) == 0);

    CHECK(runtime_file_lseek(fd, (int64_t)INTERFACE_FTX, SEEK_SET) == (int64_t)INTERFACE_FTX);
    CHECK(runtime_file_read(fd, seen, 16) == 16 && !memcmp(seen, entry, 16));
    CHECK(observed.offset == INTERFACE_FTX);
    CHECK(runtime_file_lseek(fd, 0, SEEK_CUR) == (int64_t)(INTERFACE_FTX + 16));
    CHECK(runtime_file_lseek(fd, 0, SEEK_END) == (int64_t)BIG_SIZE);
    CHECK(runtime_file_lseek(fd, -16, SEEK_END) == (int64_t)(BIG_SIZE - 16));
    CHECK(runtime_file_read(fd, seen, 32) == 16);
    runtime_file_close(fd);

    /* Served shorter than the host file with its table rewritten, as the original archive under a block patch. */
    static unsigned char table[8] = {'T', 'O', 'C', ' ', 'O', 'R', 'I', 'G'};
    const RuntimeFilePatch original = {FOUR_GIB + 64, sizeof(table), table};
    const uint64_t length = INTERFACE_FTX + 8;
    CHECK(runtime_file_overlay("/app0/big.cpk", length, &original, 1) == 0);
    const int view = (int)runtime_file_open("/app0/big.cpk", 0, 0);
    CHECK(view >= 0);
    CHECK(runtime_file_lseek(view, 0, SEEK_END) == (int64_t)length);
    CHECK(runtime_file_pread(view, seen, 16, (int64_t)INTERFACE_FTX) == 8 && !memcmp(seen, entry, 8));
    CHECK(runtime_file_pread(view, seen, 16, (int64_t)(FOUR_GIB + 64)) == 16 && !memcmp(seen, table, 8));
    CHECK(runtime_file_pread(view, seen, 16, (int64_t)(FOUR_GIB - 8)) == 16 && !memcmp(seen, straddle, 16));
    CHECK(runtime_file_lseek(view, (int64_t)INTERFACE_FTX, SEEK_SET) == (int64_t)INTERFACE_FTX);
    CHECK(runtime_file_read(view, seen, 16) == 8 && !memcmp(seen, entry, 8));
    CHECK(runtime_file_read(view, seen, 16) == 0);
    runtime_file_close(view);
    runtime_file_set_read_observer(NULL);
    remove(big);
}

static void write_records(const char *path) {
    FILE *file = fopen(path, "wb");
    if (!file) return;
    for (uint64_t i = 0; i < RECORDS; ++i) {
        const uint64_t record[2] = {i, ~i};
        fwrite(record, 1, sizeof(record), file);
    }
    fclose(file);
}

static int record_index(const unsigned char *bytes) {
    uint64_t record[2];
    memcpy(record, bytes, sizeof(record));
    return record[0] < RECORDS && record[1] == ~record[0] ? (int)record[0] : -1;
}

typedef struct {
    int fd;
    volatile int *done;
    int wrong;
    int counts[RECORDS];
} Reader;

/* pread at scattered records until the sequential reader is done; every answer is the record asked for. */
static void *scatter(void *arg) {
    Reader *r = arg;
    unsigned char bytes[RECORD];
    unsigned at = 7;
    for (int i = 0; i < 2000000 && !__atomic_load_n(r->done, __ATOMIC_ACQUIRE); ++i) {
        at = (at * 1103515245u + 12345u) % RECORDS;
        if (runtime_file_pread(r->fd, bytes, RECORD, (int64_t)at * RECORD) != RECORD || record_index(bytes) != (int)at)
            ++r->wrong;
    }
    return NULL;
}

/* read() one record at a time to the end: each read is the next record, whatever pread does meanwhile. */
static void *sequential(void *arg) {
    Reader *r = arg;
    unsigned char bytes[RECORD];
    for (int pass = 0; pass < 8; ++pass) {
        if (runtime_file_lseek(r->fd, 0, SEEK_SET) != 0) ++r->wrong;
        for (int expected = 0; expected < RECORDS; ++expected)
            if (runtime_file_read(r->fd, bytes, RECORD) != RECORD || record_index(bytes) != expected) ++r->wrong;
    }
    __atomic_store_n(r->done, 1, __ATOMIC_RELEASE);
    return NULL;
}

/* read() to the end, counting each record it got. */
static void *share(void *arg) {
    Reader *r = arg;
    unsigned char bytes[RECORD];
    for (;;) {
        const int64_t n = runtime_file_read(r->fd, bytes, RECORD);
        if (n == 0) break;
        const int index = n == RECORD ? record_index(bytes) : -1;
        if (index < 0) { ++r->wrong; break; }
        ++r->counts[index];
    }
    return NULL;
}

/* One descriptor, several threads, as the game's loader threads share an archive: pread never moves the offset read and
 * lseek work with, and two reads never get the same bytes, overlaid or not. */
static void test_shared_descriptor(const char *app0) {
    char path[700];
    snprintf(path, sizeof(path), "%s/records.cpk", app0);
    write_records(path);
    snprintf(path, sizeof(path), "%s/records_overlaid.cpk", app0);
    write_records(path);
    CHECK(runtime_file_overlay("/app0/records_overlaid.cpk", (uint64_t)RECORDS * RECORD, NULL, 0) == 0);

    const char *const guests[] = {"/app0/records.cpk", "/app0/records_overlaid.cpk"};
    for (size_t g = 0; g < sizeof(guests) / sizeof(*guests); ++g) {
        const int fd = (int)runtime_file_open(guests[g], 0, 0);
        CHECK(fd >= 0);
        volatile int done = 0;
        static Reader sequential_reader, scattered_reader;
        memset(&sequential_reader, 0, sizeof(sequential_reader));
        memset(&scattered_reader, 0, sizeof(scattered_reader));
        sequential_reader.fd = scattered_reader.fd = fd;
        sequential_reader.done = scattered_reader.done = &done;
        pthread_t a, b;
        pthread_create(&a, NULL, sequential, &sequential_reader);
        pthread_create(&b, NULL, scatter, &scattered_reader);
        pthread_join(a, NULL);
        pthread_join(b, NULL);
        if (sequential_reader.wrong || scattered_reader.wrong)
            printf("%s: %d sequential and %d positioned reads got other bytes\n", guests[g], sequential_reader.wrong,
                   scattered_reader.wrong);
        CHECK(sequential_reader.wrong == 0 && scattered_reader.wrong == 0);

        static Reader first, second;
        memset(&first, 0, sizeof(first));
        memset(&second, 0, sizeof(second));
        first.fd = second.fd = fd;
        CHECK(runtime_file_lseek(fd, 0, SEEK_SET) == 0);
        pthread_create(&a, NULL, share, &first);
        pthread_create(&b, NULL, share, &second);
        pthread_join(a, NULL);
        pthread_join(b, NULL);
        int once = 0;
        for (int i = 0; i < RECORDS; ++i) once += first.counts[i] + second.counts[i] == 1;
        if (once != RECORDS || first.wrong || second.wrong)
            printf("%s: %d of %d records read exactly once by two threads\n", guests[g], once, RECORDS);
        CHECK(once == RECORDS && first.wrong == 0 && second.wrong == 0);
        runtime_file_close(fd);
    }
}

int main(void) {
    char app0[512], user[512];
    snprintf(app0, sizeof(app0), "%s/io-tests", DCP_FILE_IO_TEST_ROOT);
    snprintf(user, sizeof(user), "%s/user", app0);
    make_dir(DCP_FILE_IO_TEST_ROOT);
    make_dir(app0);
    make_dir(user);
    runtime_file_configure(app0, user);

    test_offsets_past_4gib(app0);
    test_shared_descriptor(app0);

    printf("runtime file I/O tests: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
