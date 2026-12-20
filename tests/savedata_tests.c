/* Focused tests of the save-data mounts and the Japanese startup save hook. The save code is compiled in directly and
 * called through its export names, as the guest calls it. No game files, no window. */
#include "runtime_savedata.c"
#include "startup_save_hook.h"
#include "runtime_cheats.h"
#include "runtime_integrity.h"
#include <stdlib.h>
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef DCP_SAVEDATA_TEST_ROOT
#define DCP_SAVEDATA_TEST_ROOT "savedata-tests"
#endif

static char user_dir[1024];
static char mounted_host[1024];
const char *runtime_file_user_dir(void) { return user_dir; }
int runtime_file_mount(const char *guest, const char *host) {
    (void)guest;
    snprintf(mounted_host, sizeof(mounted_host), "%s", host);
    return 0;
}
void runtime_file_unmount(const char *guest) { (void)guest; }
static int fake_save_writes, saves_synced;
int runtime_file_save_writes(void) { return fake_save_writes; }
void runtime_file_sync_saves(void) { ++saves_synced; }
uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *name) {
    for (size_t i = 0; i < count; ++i) if (!strcmp(table[i].name, name)) return (uintptr_t)table[i].function;
    return 0;
}
#ifdef _WIN32
int compat_remove_tree(const char *path) { (void)path; return 0; }
#endif

/* A write of the store the test stops half way: `reached` tells it got there, `open` lets it go on. */
static struct {
    pthread_mutex_t lock;
    pthread_cond_t changed;
    int closed, reached;
} gate = {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0, 0};
static void pass_gate(void) {
    pthread_mutex_lock(&gate.lock);
    gate.reached += gate.closed;
    pthread_cond_broadcast(&gate.changed);
    while (gate.closed) pthread_cond_wait(&gate.changed, &gate.lock);
    pthread_mutex_unlock(&gate.lock);
}
static void set_gate(int closed) {
    pthread_mutex_lock(&gate.lock);
    gate.closed = closed, gate.reached = 0;
    pthread_cond_broadcast(&gate.changed);
    pthread_mutex_unlock(&gate.lock);
}
static void await_gate(void) {
    pthread_mutex_lock(&gate.lock);
    while (!gate.reached) pthread_cond_wait(&gate.changed, &gate.lock);
    pthread_mutex_unlock(&gate.lock);
}

/* A hit and what the writer does with it, as one step. */
static void hit(int benefit, uint64_t unit) {
    runtime_integrity_cheat_benefit(benefit, unit);
    runtime_integrity_flush();
}
static void hit_party(void) {
    runtime_integrity_cheat_used();
    runtime_integrity_flush();
}
static void change_campaign(void) {
    runtime_integrity_campaign_changed();
    runtime_integrity_flush();
}

/* launcher/character_integrity.cpp, recorded instead of written. */
static char flags_asked[80];
int dcp_session_integrity_flags(const char *user, const char *title, const char *dir) {
    (void)user;
    snprintf(flags_asked, sizeof(flags_asked), "%s/%s", title, dir ? dir : "*");
    return 2;
}
static struct { int calls, fail, count; unsigned bits; char ids[8][33], title[16], dir[33], campaign[33]; } character_marks;
int dcp_character_integrity_mark(const char *user, const char *title, const char *dir, const char *const *scopes, int count,
                                   unsigned bits) {
    (void)user;
    pass_gate();
    ++character_marks.calls;
    character_marks.bits = bits;
    snprintf(character_marks.title, sizeof(character_marks.title), "%s", title);
    snprintf(character_marks.dir, sizeof(character_marks.dir), "%s", dir);
    character_marks.campaign[0] = 0;
    if (character_marks.fail) return 0;
    for (int i = 0; i < count && character_marks.count < 8; ++i)
        snprintf(character_marks.ids[character_marks.count++], 33, "%s", scopes[i]);
    return 1;
}

static const char *live_campaign = "";
int dcp_live_campaign(char *generation, size_t size) {
    snprintf(generation, size, "%s", live_campaign);
    return live_campaign[0] != 0;
}
int dcp_character_integrity_mark_in(const char *user, const char *title, const char *dir, const char *generation,
                                    const char *const *scopes, int count, unsigned bits) {
    const int marked = dcp_character_integrity_mark(user, title, dir, scopes, count, bits);
    snprintf(character_marks.campaign, sizeof(character_marks.campaign), "%s", generation);
    return marked;
}

/* a... units are this PC's human seats, b... an AI ally, anything else unknown. */
static int fake_unit_character(uint64_t unit, char id[RUNTIME_INTEGRITY_ID]) {
    if (unit == 0xa) {
        snprintf(id, RUNTIME_INTEGRITY_ID, "%s", "a0000000000000000000000000000000");
        return 1;
    }
    return unit == 0xb ? 0 : -1;
}
static struct { int calls, fail; char title[16], dir[33]; } settles;
static int befores, afters, settles_at_before, settles_at_after;
static void before_save(void) { ++befores, settles_at_before = settles.calls; }
static void after_save(void) { ++afters, settles_at_after = settles.calls; }
int dcp_character_integrity_settle(const char *user, const char *title, const char *dir) {
    (void)user;
    pass_gate();
    ++settles.calls;
    snprintf(settles.title, sizeof(settles.title), "%s", title);
    snprintf(settles.dir, sizeof(settles.dir), "%s", dir);
    return !settles.fail;
}
static int recoveries;
int dcp_character_integrity_recover(const char *user) {
    (void)user;
    ++recoveries;
    return 1;
}
int dcp_character_integrity(const char *user, const char *title, const char *dir, const char *character) {
    (void)user, (void)title, (void)dir;
    return character && character[0] == 'e' ? 2 : 0;
}

/* An l... id is the published one of the character with the same digits. */
int dcp_character_integrity_same(const char *user, const char *title, const char *dir, const char *scope, const char *character) {
    (void)user, (void)title, (void)dir;
    return character[0] == 'l' && !strncmp(character + 1, scope, 31);
}

static int roster_size;
static int fake_roster(char ids[RUNTIME_INTEGRITY_ROSTER][RUNTIME_INTEGRITY_ID]) {
    static const char *const party[] = {"a0000000000000000000000000000000", "b0000000000000000000000000000000",
                                        "c0000000000000000000000000000000"};
    for (int i = 0; i < roster_size; ++i) snprintf(ids[i], RUNTIME_INTEGRITY_ID, "%s", party[i]);
    return roster_size;
}

typedef int32_t (ABI *InitializeFn)(const void *);
typedef int32_t (ABI *TerminateFn)(void);
typedef int32_t (ABI *Mount2Fn)(const Mount2 *, MountResult *);
typedef int32_t (ABI *UmountFn)(const MountPoint *);

#define GUEST_CREATE_MODE (MODE_CREATE | MODE_COPY_ICON | 2)

static int checks, failures;
#define CHECK(condition) do { ++checks; if (!(condition)) { ++failures; printf("FAIL line %d: %s\n", __LINE__, #condition); } } while (0)

static uintptr_t guest(const char *name) { return runtime_savedata_resolve(name); }

static void wipe(const char *path) {
    struct stat st;
    if (stat(path, &st)) return;
    if (!S_ISDIR(st.st_mode)) { unlink(path); return; }
    DIR *d = opendir(path);
    for (struct dirent *e; d && (e = readdir(d));) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char child[1100];
        snprintf(child, sizeof(child), "%s/%s", path, e->d_name);
        wipe(child);
    }
    if (d) closedir(d);
    rmdir(path);
}
static void tree_mkdir(const char *path) {
    char buffer[1100];
    snprintf(buffer, sizeof(buffer), "%s", path);
    for (char *p = buffer + 1; *p; ++p) if (*p == '/') { *p = 0; mkdir(buffer, 0755); *p = '/'; }
    mkdir(buffer, 0755);
}
static int is_dir(const char *path) { struct stat st; return !stat(path, &st) && S_ISDIR(st.st_mode); }
static int is_file(const char *path) { struct stat st; return !stat(path, &st) && S_ISREG(st.st_mode); }
static void write_text(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    if (f) { fputs(text, f); fclose(f); }
}
static int read_text(const char *path, char *out, size_t size) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(out, 1, size - 1, f);
    fclose(f);
    out[n] = 0;
    return 1;
}

static char root_dir[1024];
static void save_dir_path(char *out, size_t size, const char *title, const char *dir) {
    snprintf(out, size, "%s/savedata/1/%s/%s", user_dir, title, dir);
}
static void begin(const char *name, const char *title) {
    snprintf(root_dir, sizeof(root_dir), "%s/%s", DCP_SAVEDATA_TEST_ROOT, name);
    wipe(root_dir);
    tree_mkdir(root_dir);
    snprintf(user_dir, sizeof(user_dir), "%s/user", root_dir);
    tree_mkdir(user_dir);
    runtime_savedata_configure(title);
    ((InitializeFn)guest("sceSaveDataInitialize3"))(NULL);
}
static void end(void) { ((TerminateFn)guest("sceSaveDataTerminate"))(); }

static int32_t mount_save(int32_t user, const char *dir_name, uint32_t mode, MountResult *out) {
    DirName dir;
    memset(&dir, 0, sizeof(dir));
    snprintf(dir.data, sizeof(dir.data), "%s", dir_name);
    Mount2 request;
    memset(&request, 0, sizeof(request));
    request.user = user;
    request.dir = &dir;
    request.blocks = 32768;
    request.mode = mode;
    return ((Mount2Fn)guest("sceSaveDataMount2"))(&request, out);
}
static void unmount_save(const MountResult *mounted) { ((UmountFn)guest("sceSaveDataUmount"))(&mounted->point); }

static void test_missing_save_is_not_found_for_every_title(void) {
    const char *titles[] = {"CUSA07001", "CUSA10454", "CUSA10209"};
    for (size_t i = 0; i < sizeof(titles) / sizeof(*titles); ++i) {
        begin(titles[i], titles[i]);
        char save[1200];
        save_dir_path(save, sizeof(save), titles[i], "SAVEDATA00");
        MountResult mounted;
        CHECK(mount_save(1, "SAVEDATA00", MODE_RDONLY, &mounted) == ERR_NOT_FOUND);
        CHECK(!is_dir(save));
        end();
    }
}

static void test_other_names_and_modes_are_not_found(void) {
    begin("other", "CUSA07001");
    char other[1200], startup[1200];
    save_dir_path(other, sizeof(other), "CUSA07001", "SAVEDATA01");
    save_dir_path(startup, sizeof(startup), "CUSA07001", "SAVEDATA00");
    MountResult mounted;
    CHECK(mount_save(1, "SAVEDATA01", MODE_RDONLY, &mounted) == ERR_NOT_FOUND);
    CHECK(mount_save(1, "SAVEDATA00", 2, &mounted) == ERR_NOT_FOUND);
    CHECK(mount_save(1, "SAVEDATA00", 3, &mounted) == ERR_NOT_FOUND);
    CHECK(!is_dir(other) && !is_dir(startup));
    end();
}

static void test_guest_create_mount_then_existing_load(void) {
    begin("create", "CUSA07001");
    char save[1200], param[1300], save_file[1300], us_save[1200];
    save_dir_path(save, sizeof(save), "CUSA07001", "SAVEDATA00");
    save_dir_path(us_save, sizeof(us_save), "CUSA10454", "SAVEDATA00");
    snprintf(param, sizeof(param), "%s.sce_sys/param.bin", save);
    snprintf(save_file, sizeof(save_file), "%s/SAVE0.DAT", save);

    MountResult created;
    CHECK(mount_save(1, "SAVEDATA00", GUEST_CREATE_MODE, &created) == 0);
    CHECK(created.status == 1);
    CHECK(is_dir(save) && is_file(param) && !is_dir(us_save));
    CHECK(!is_file(save_file));
    CHECK(!strcmp(mounted_host, save));
    write_text(save_file, "guest save");
    unmount_save(&created);

    MountResult loaded;
    CHECK(mount_save(1, "SAVEDATA00", MODE_RDONLY, &loaded) == 0);
    CHECK(loaded.status == 0);
    char text[64];
    CHECK(read_text(save_file, text, sizeof(text)) && !strcmp(text, "guest save"));
    unmount_save(&loaded);
    end();
}

static void test_existing_save_is_not_recreated(void) {
    begin("existing", "CUSA07001");
    char save[1200], meta[1300], save_file[1300], param_file[1300], text[64];
    save_dir_path(save, sizeof(save), "CUSA07001", "SAVEDATA00");
    snprintf(meta, sizeof(meta), "%s.sce_sys", save);
    snprintf(save_file, sizeof(save_file), "%s/SAVE0.DAT", save);
    snprintf(param_file, sizeof(param_file), "%s/param.bin", meta);
    tree_mkdir(save);
    tree_mkdir(meta);
    write_text(save_file, "keep");
    write_text(param_file, "param");

    MountResult mounted;
    CHECK(mount_save(1, "SAVEDATA00", MODE_RDONLY, &mounted) == 0 && mounted.status == 0);
    unmount_save(&mounted);
    CHECK(mount_save(1, "SAVEDATA00", GUEST_CREATE_MODE, &mounted) == ERR_EXISTS);
    CHECK(read_text(save_file, text, sizeof(text)) && !strcmp(text, "keep"));
    CHECK(read_text(param_file, text, sizeof(text)) && !strcmp(text, "param"));
    end();
}

static void test_create_failure_propagates(void) {
    begin("create_failure", "CUSA07001");
    char parent[1200], blocker[1300];
    snprintf(parent, sizeof(parent), "%s/savedata/1", user_dir);
    snprintf(blocker, sizeof(blocker), "%s/CUSA07001", parent);
    tree_mkdir(parent);
    write_text(blocker, "not a directory");

    MountResult mounted;
    CHECK(mount_save(1, "SAVEDATA00", MODE_CREATE, &mounted) == ERR_INTERNAL);
    CHECK(is_file(blocker));
    end();
}

static char *capture_stdout_begin(const char *path) {
    fflush(stdout);
    int *saved = malloc(sizeof(int));
    *saved = dup(STDOUT_FILENO);
    freopen(path, "w", stdout);
    return (char *)saved;
}
static void capture_stdout_end(char *saved) {
    fflush(stdout);
    dup2(*(int *)saved, STDOUT_FILENO);
    close(*(int *)saved);
    free(saved);
}

static void test_failed_mount_is_logged_without_changing_the_result(void) {
    begin("mount_log", "CUSA07001");
    char log_path[1200];
    snprintf(log_path, sizeof(log_path), "%s/stdout.log", root_dir);
    char text[1024];

    /* A missing directory: the error, mode and directory name all reach the log. */
    char *saved = capture_stdout_begin(log_path);
    MountResult mounted;
    int32_t r = mount_save(1, "SAVEDATA00", MODE_RDONLY, &mounted);
    capture_stdout_end(saved);
    CHECK(r == ERR_NOT_FOUND);
    CHECK(read_text(log_path, text, sizeof(text)));
    char expect_error[64], expect_mode[32];
    snprintf(expect_error, sizeof(expect_error), "error=%#x", (unsigned)ERR_NOT_FOUND);
    snprintf(expect_mode, sizeof(expect_mode), "mode=%#x", (unsigned)MODE_RDONLY);
    CHECK(strstr(text, "SAVEDATA00") != NULL);
    CHECK(strstr(text, expect_error) != NULL);
    CHECK(strstr(text, expect_mode) != NULL);

    /* An invalid, unprintable directory name is not echoed into the log. */
    saved = capture_stdout_begin(log_path);
    DirName bad;
    memset(&bad, 'A', sizeof(bad)); /* 32 bytes, no NUL: valid_name() rejects it */
    Mount2 request;
    memset(&request, 0, sizeof(request));
    request.user = 1;
    request.dir = &bad;
    request.mode = MODE_RDONLY;
    r = ((Mount2Fn)guest("sceSaveDataMount2"))(&request, &mounted);
    capture_stdout_end(saved);
    CHECK(r == ERR_PARAMETER);
    CHECK(read_text(log_path, text, sizeof(text)));
    CHECK(strstr(text, "(unnamed)") != NULL);
    CHECK(strncmp(text, "AAAA", 4) != 0);

    /* The successful create that follows is not reported as a failure. */
    saved = capture_stdout_begin(log_path);
    r = mount_save(1, "SAVEDATA00", GUEST_CREATE_MODE, &mounted);
    capture_stdout_end(saved);
    CHECK(r == 0);
    CHECK(read_text(log_path, text, sizeof(text)));
    CHECK(strstr(text, "failed") == NULL);
    unmount_save(&mounted);

    /* Mounting it again while it is still mounted: same error, logged the same way. */
    MountResult first;
    CHECK(mount_save(1, "SAVEDATA00", MODE_RDONLY, &first) == 0);
    saved = capture_stdout_begin(log_path);
    r = mount_save(1, "SAVEDATA00", MODE_RDONLY, &mounted);
    capture_stdout_end(saved);
    CHECK(r == ERR_BAD_MOUNTED);
    CHECK(read_text(log_path, text, sizeof(text)));
    snprintf(expect_error, sizeof(expect_error), "error=%#x", (unsigned)ERR_BAD_MOUNTED);
    CHECK(strstr(text, expect_error) != NULL);
    unmount_save(&first);
    end();
}

enum { IMAGE_SIZE = 0x11e8060, STUB_ROOM = 0x1000 };
enum { SCENE_BYTES = 0x100, CONTROLLER_BYTES = 0x200, T_CATEGORY = 0x70, T_BLOCK_OWNER = 0xe8 };
enum { STEP_ASK = 1, STEP_CREATE = 3, STEP_TITLE = 4, CATEGORY_NONE = 0, CATEGORY_MISSING = 3, CATEGORY_OTHER = 6 };

static uint64_t block_owner_seen, accepted_block, accepted_controller;
static int accept_calls;
static uint64_t GUEST_HOOK_ABI fake_block(uint64_t owner) {
    block_owner_seen = owner;
    return owner + 0x20eb07;
}
static void GUEST_HOOK_ABI fake_accept(uint64_t block, uint64_t controller) {
    ++accept_calls;
    accepted_block = block;
    accepted_controller = controller;
}

typedef struct {
    uint8_t controller[CONTROLLER_BYTES];
    uint8_t scene[SCENE_BYTES];
} Startup;

static void startup_setup(Startup *s, int32_t category) {
    memset(s, 0, sizeof(*s));
    uint64_t owner = 0x1000;
    memcpy(s->controller + T_BLOCK_OWNER, &owner, sizeof(owner));
    memcpy(s->scene + T_CATEGORY, &category, sizeof(category));
    startup_save_set_functions(fake_block, fake_accept);
    block_owner_seen = accepted_block = accepted_controller = 0;
    accept_calls = 0;
}

static uint64_t set_step(Startup *s, uint64_t kind, uint64_t step) {
    GuestRegs regs;
    memset(&regs, 0, sizeof(regs));
    regs.r12 = (uint64_t)(uintptr_t)s->controller;
    regs.r15 = (uint64_t)(uintptr_t)s->scene;
    regs.rsi = kind;
    regs.rdx = step;
    startup_save_step_hook(&regs);
    return regs.rdx;
}

static void set_category(Startup *s, int32_t category) {
    memcpy(s->scene + T_CATEGORY, &category, sizeof(category));
}

static uint8_t *new_image(const StartupSaveRecord *r, int valid) {
    uint8_t *image = calloc(1, r->image.size + STUB_ROOM);
    if (!image) return NULL;
    memcpy(image + r->step_offset, r->step_original, STARTUP_SAVE_SITE_LENGTH);
    memcpy(image + r->save_offset, r->save_prologue, STARTUP_SAVE_PROLOGUE_LENGTH);
    memcpy(image + r->accept_offset, r->accept_prologue, STARTUP_SAVE_PROLOGUE_LENGTH);
    if (!valid) image[r->accept_offset] ^= 1;
    return image;
}

static void test_missing_save_enters_the_guest_create_step(void) {
    Startup s;
    startup_setup(&s, CATEGORY_MISSING);
    CHECK(set_step(&s, 1, STEP_ASK) == STEP_CREATE);
    CHECK(accept_calls == 0);
}

static void test_finished_create_continues_through_the_successful_load_path(void) {
    Startup s;
    startup_setup(&s, CATEGORY_MISSING);
    set_step(&s, 1, STEP_ASK);
    set_category(&s, CATEGORY_NONE);
    CHECK(set_step(&s, 1, STEP_TITLE) == STEP_TITLE);
    CHECK(accept_calls == 1);
    CHECK(block_owner_seen == 0x1000 && accepted_block == 0x1000 + 0x20eb07);
    CHECK(accepted_controller == (uint64_t)(uintptr_t)s.controller);
    CHECK(set_step(&s, 1, STEP_TITLE) == STEP_TITLE && accept_calls == 1);
}

static void test_failed_create_does_not_continue(void) {
    Startup s;
    startup_setup(&s, CATEGORY_MISSING);
    set_step(&s, 1, STEP_ASK);
    set_category(&s, CATEGORY_OTHER);
    set_step(&s, 1, STEP_TITLE);
    CHECK(accept_calls == 0);
}

static void test_existing_save_runs_no_compatibility_behavior(void) {
    Startup s;
    startup_setup(&s, CATEGORY_NONE);
    CHECK(set_step(&s, 1, STEP_ASK) == STEP_ASK);
    CHECK(set_step(&s, 1, STEP_TITLE) == STEP_TITLE);
    CHECK(accept_calls == 0);
}

static void test_other_errors_keep_the_question(void) {
    Startup s;
    startup_setup(&s, CATEGORY_OTHER);
    CHECK(set_step(&s, 1, STEP_ASK) == STEP_ASK);
    CHECK(set_step(&s, 2, STEP_ASK) == STEP_ASK);
}

static void test_records_are_explicit_per_build(void) {
    CHECK(!strcmp(startup_save_records[0].build, "CUSA07001 1.00 Japan"));
    CHECK(startup_save_records[0].step_offset == 0x4dbb00 && startup_save_records[0].save_offset == 0x812c0 &&
          startup_save_records[0].accept_offset == 0x8b230 && startup_save_records[0].image.entry == 0x54a800);
    CHECK(!strcmp(startup_save_records[1].build, "CUSA07001 1.02 Japan"));
    CHECK(startup_save_records[1].step_offset == 0x4dc060 && startup_save_records[1].save_offset == 0x813a0 &&
          startup_save_records[1].accept_offset == 0x8b4d0 && startup_save_records[1].image.entry == 0x54a660);
    CHECK(!strcmp(startup_save_records[2].build, "CUSA07001 1.03 Japan"));
    CHECK(startup_save_records[2].step_offset == 0x4dc120 && startup_save_records[2].save_offset == 0x813a0 &&
          startup_save_records[2].accept_offset == 0x8b4d0 && startup_save_records[2].image.entry == 0x54a720);
    CHECK(!strcmp(startup_save_records[3].build, "CUSA10487 1.03 Europe"));
    CHECK(startup_save_records[3].step_offset == 0x4ddbb0 && startup_save_records[3].save_offset == 0x81a20 &&
          startup_save_records[3].accept_offset == 0x8bb50 && startup_save_records[3].image.size == 0x11f8060 &&
          startup_save_records[3].image.entry == 0x54c6a0);
    for (size_t i = 0; i < STARTUP_SAVE_RECORD_COUNT; ++i)
        CHECK(startup_save_hook_wanted(startup_save_records[i].image.size, startup_save_records[i].image.entry));
    CHECK(!startup_save_hook_wanted(0x11e8060, 0x54a801) && !startup_save_hook_wanted(0x1000000, 0x54a800));
}

static void test_each_listed_build_installs_its_own_record(void) {
    for (size_t i = 0; i < STARTUP_SAVE_RECORD_COUNT; ++i) {
        const StartupSaveRecord *r = &startup_save_records[i];
        uint8_t *image = new_image(r, 1);
        CHECK(image != NULL);
        if (!image) return;
        CHECK(startup_save_hook_install(image, r->image.size, r->image.entry, image + r->image.size, STUB_ROOM) == 1);
        CHECK(image[r->step_offset] == 0xe9);
        free(image);
    }
}

static void test_wrong_original_bytes_reject_installation(void) {
    const StartupSaveRecord *r = &startup_save_records[2];
    uint8_t *image = new_image(r, 1);
    CHECK(image != NULL);
    if (!image) return;
    image[r->step_offset + 1] ^= 1;
    CHECK(startup_save_hook_install(image, IMAGE_SIZE, r->image.entry, image + IMAGE_SIZE, STUB_ROOM) == 0);
    CHECK(image[r->step_offset] == 0x48);
    free(image);
    image = new_image(r, 0);
    CHECK(image != NULL);
    if (!image) return;
    CHECK(startup_save_hook_install(image, IMAGE_SIZE, r->image.entry, image + IMAGE_SIZE, STUB_ROOM) == 0);
    CHECK(image[r->step_offset] == 0x48);
    free(image);
}

static void test_us_and_other_builds_get_no_hook(void) {
    const StartupSaveRecord *r = &startup_save_records[2];
    const struct { uint64_t size, entry; } others[] = {
        {0x11f8060, 0x54c690},
        {IMAGE_SIZE, 0x54c690},
        {IMAGE_SIZE, 0x54a721},
    };
    for (size_t i = 0; i < sizeof(others) / sizeof(*others); ++i) {
        uint8_t *image = calloc(1, others[i].size + STUB_ROOM);
        CHECK(image != NULL);
        if (!image) return;
        memcpy(image + r->step_offset, r->step_original, STARTUP_SAVE_SITE_LENGTH);
        CHECK(startup_save_hook_install(image, others[i].size, others[i].entry, image + others[i].size, STUB_ROOM) == 0);
        CHECK(image[r->step_offset] == 0x48);
        free(image);
    }
}

static void test_a_build_never_uses_another_builds_record(void) {
    const StartupSaveRecord *v103 = &startup_save_records[2];
    uint8_t *image = new_image(v103, 1);
    CHECK(image != NULL);
    if (!image) return;
    CHECK(startup_save_hook_install(image, IMAGE_SIZE, startup_save_records[1].image.entry, image + IMAGE_SIZE, STUB_ROOM) == 0);
    CHECK(image[v103->step_offset] == 0x48);
    free(image);

    /* CUSA10454 1.00 has the size of CUSA10487 1.03; only the entry tells them apart. */
    const StartupSaveRecord *europe = &startup_save_records[3];
    image = new_image(europe, 1);
    CHECK(image != NULL);
    if (!image) return;
    CHECK(startup_save_hook_install(image, europe->image.size, 0x54c690, image + europe->image.size, STUB_ROOM) == 0);
    CHECK(image[europe->step_offset] == 0x48);
    free(image);
}

typedef int32_t (ABI *DeleteFn)(const Delete *);

/* Boss Battle: isolation copies the campaign saves and every later save operation, delete included, uses the copy until
 * the release; then the campaign saves are the ones used again, and the next session starts from a fresh copy. */
static void test_boss_battle_isolation_keeps_the_campaign_save(void) {
    begin("isolation", "CUSA10454");
    char campaign[1200], campaign_file[1300], copy[1200], copy_file[1300], copy_param[1300];
    save_dir_path(campaign, sizeof(campaign), "CUSA10454", "SAVEDATA00");
    snprintf(campaign_file, sizeof(campaign_file), "%s/SAVE0.DAT", campaign);
    snprintf(copy, sizeof(copy), "%s/boss_battle/savedata/1/CUSA10454/SAVEDATA00", user_dir);
    snprintf(copy_file, sizeof(copy_file), "%s/SAVE0.DAT", copy);
    snprintf(copy_param, sizeof(copy_param), "%s.sce_sys/param.bin", copy);

    MountResult mounted;
    CHECK(mount_save(1, "SAVEDATA00", GUEST_CREATE_MODE, &mounted) == 0);
    write_text(campaign_file, "campaign");
    CHECK(!runtime_savedata_isolate() && !runtime_savedata_isolated()); /* never while a save is mounted */
    unmount_save(&mounted);

    write_text(copy_file, "stale"); /* an older session's copy is replaced */
    CHECK(runtime_savedata_isolate() && runtime_savedata_isolated());
    char text[64];
    CHECK(read_text(copy_file, text, sizeof(text)) && !strcmp(text, "campaign") && is_file(copy_param));

    CHECK(mount_save(1, "SAVEDATA00", MODE_RDONLY, &mounted) == 0 && !strcmp(mounted_host, copy));
    write_text(copy_file, "boss battle");
    unmount_save(&mounted);
    CHECK(read_text(campaign_file, text, sizeof(text)) && !strcmp(text, "campaign"));

    CHECK(runtime_savedata_protects(campaign_file) && runtime_savedata_protects(campaign));
    CHECK(!runtime_savedata_protects(copy_file) && !runtime_savedata_protects(NULL));
    CHECK(runtime_savedata_isolate()); /* already isolated: no second copy */
    CHECK(read_text(copy_file, text, sizeof(text)) && !strcmp(text, "boss battle"));

    DirName dir;
    memset(&dir, 0, sizeof(dir));
    snprintf(dir.data, sizeof(dir.data), "SAVEDATA00");
    Delete request;
    memset(&request, 0, sizeof(request));
    request.user = 1;
    request.dir = &dir;
    ((DeleteFn)guest("sceSaveDataDelete"))(&request);
    CHECK(is_file(campaign_file));

    runtime_savedata_release();
    CHECK(!runtime_savedata_isolated() && !runtime_savedata_protects(campaign_file));
    CHECK(mount_save(1, "SAVEDATA00", MODE_RDONLY, &mounted) == 0 && !strcmp(mounted_host, campaign));
    unmount_save(&mounted);
    write_text(campaign_file, "campaign after");
    CHECK(runtime_savedata_isolate());
    CHECK(read_text(copy_file, text, sizeof(text)) && !strcmp(text, "campaign after"));
    runtime_savedata_release();
    runtime_savedata_release();
    CHECK(!runtime_savedata_isolated());
    end();
}

/* Character integrity: a cheat marks the campaign save last mounted, once per save; never before a campaign save was mounted,
 * and never while Boss Battle uses its copy. Without a known party the character cannot be resolved: the save's shared
 * scope says so (cheat | unresolved). Runs first: nothing has been mounted in this process yet. */
#define UNRESOLVED_CHEAT 9u
static void test_cheat_use_marks_only_the_campaign_save(void) {
    begin("integrity", "CUSA10209");
    char title[16] = "", dir[33] = "";
    MountResult mounted;
    memset(&character_marks, 0, sizeof(character_marks));
    CHECK(runtime_savedata_campaign(title, sizeof(title), dir, sizeof(dir)) == 0 && !runtime_savedata_campaign_marker());
    hit_party();
    CHECK(character_marks.calls == 0);
    CHECK(runtime_integrity_session_flags() == 2 && !strcmp(flags_asked, "CUSA10209/*"));

    CHECK(mount_save(1, "SAVEDATA00", GUEST_CREATE_MODE, &mounted) == 0);
    const unsigned first = runtime_savedata_campaign(title, sizeof(title), dir, sizeof(dir));
    CHECK(first && !strcmp(title, "CUSA10209") && !strcmp(dir, "SAVEDATA00") && runtime_savedata_campaign_marker() == first);
    hit_party();
    hit_party();
    CHECK(character_marks.calls == 1 && character_marks.bits == UNRESOLVED_CHEAT && !strcmp(character_marks.ids[0], "shared") &&
          !strcmp(character_marks.title, "CUSA10209") && !strcmp(character_marks.dir, "SAVEDATA00"));
    CHECK(runtime_integrity_session_flags() == 2 && !strcmp(flags_asked, "CUSA10209/SAVEDATA00"));
    unmount_save(&mounted);

    CHECK(runtime_savedata_isolate() && runtime_savedata_campaign_marker() == 0);
    CHECK(mount_save(1, "SAVEDATA01", GUEST_CREATE_MODE, &mounted) == 0); /* a save made inside the Boss Battle copy */
    hit_party();
    CHECK(character_marks.calls == 1);
    CHECK(runtime_savedata_campaign(title, sizeof(title), dir, sizeof(dir)) == first && !strcmp(dir, "SAVEDATA00"));
    CHECK(runtime_integrity_session_flags() == 2 && !strcmp(flags_asked, "CUSA10209/SAVEDATA00"));
    unmount_save(&mounted);
    runtime_savedata_release();
    hit_party();
    CHECK(character_marks.calls == 1 && runtime_savedata_campaign_marker() == first);

    CHECK(mount_save(1, "SAVEDATA01", GUEST_CREATE_MODE, &mounted) == 0);
    unmount_save(&mounted);
    hit_party();
    CHECK(character_marks.calls == 2 && !strcmp(character_marks.dir, "SAVEDATA01"));

    character_marks.fail = 1;
    CHECK(mount_save(1, "SAVEDATA02", GUEST_CREATE_MODE, &mounted) == 0);
    unmount_save(&mounted);
    for (int i = 0; i < 6; ++i) hit_party();
    CHECK(character_marks.calls == 5); /* a file that cannot be written is tried a few times, not on every hit */
    CHECK(runtime_integrity_unwritten() == 1 && runtime_integrity_session_flags() == 3);
    character_marks.fail = 0;
    runtime_integrity_finish(); /* the process ends: one more try */
    CHECK(character_marks.calls == 6 && !strcmp(character_marks.dir, "SAVEDATA02") && !runtime_integrity_unwritten());
    CHECK(runtime_integrity_session_flags() == 2);
    end();
}

/* With the party known, a cheat marks each local human seat's character once per save, never the whole save. */
static void test_cheat_use_marks_the_party_characters(void) {
    begin("integrity-party", "CUSA10209");
    MountResult mounted;
    memset(&character_marks, 0, sizeof(character_marks));
    runtime_integrity_set_roster(fake_roster);
    roster_size = 1;
    CHECK(mount_save(1, "SAVEDATA03", GUEST_CREATE_MODE, &mounted) == 0);
    unmount_save(&mounted);
    hit_party();
    hit_party();
    CHECK(character_marks.calls == 1 && character_marks.count == 1 && !strcmp(character_marks.ids[0], "a0000000000000000000000000000000"));
    roster_size = 3;
    hit_party();
    CHECK(character_marks.calls == 2 && character_marks.count == 3 && !strcmp(character_marks.ids[2], "c0000000000000000000000000000000"));
    hit_party();
    CHECK(character_marks.calls == 2 && character_marks.bits == 1);
    roster_size = 0;
    hit_party();
    CHECK(character_marks.calls == 3 && character_marks.bits == UNRESOLVED_CHEAT && !strcmp(character_marks.ids[3], "shared"));
    CHECK(runtime_integrity_character_flags("e0000000000000000000000000000000") == 2 &&
          runtime_integrity_character_flags("a0000000000000000000000000000000") == 0);
    runtime_integrity_set_roster(NULL);
    end();
}

static void print_marks(void) {
    printf("  save %s/%s: %d call(s), %d id(s), last bits %u:", character_marks.title, character_marks.dir, character_marks.calls,
           character_marks.count, character_marks.bits);
    for (int i = 0; i < character_marks.count; ++i) printf(" %s", character_marks.ids[i]);
    printf("\n");
}
#define CHECK_MARKS(condition) do { const int before = failures; CHECK(condition); if (failures != before) print_marks(); } while (0)

/* Each cheat marks only what gained: one character, the shared gold, or nothing beyond the session for an AI ally. */
static void test_cheat_marks_only_its_beneficiary(void) {
    begin("integrity-benefit", "CUSA10209");
    MountResult mounted;
    memset(&character_marks, 0, sizeof(character_marks));
    runtime_integrity_set_unit_character(fake_unit_character);
    CHECK(mount_save(1, "SAVEDATA04", GUEST_CREATE_MODE, &mounted) == 0);
    unmount_save(&mounted);
    hit(CHEAT_BENEFIT_UNIT, 0xb);
    CHECK(character_marks.calls == 0);
    hit(CHEAT_BENEFIT_UNIT, 0xa);
    hit(CHEAT_BENEFIT_UNIT, 0xa);
    CHECK(character_marks.calls == 1 && character_marks.count == 1 && !strcmp(character_marks.ids[0], "a0000000000000000000000000000000"));
    hit(CHEAT_BENEFIT_SHARED, 0);
    CHECK(character_marks.calls == 2 && !strcmp(character_marks.ids[1], "shared") && character_marks.bits == 1);
    hit(CHEAT_BENEFIT_UNIT, 0xc); /* unresolved: the shared scope again, now with bit 8 */
    CHECK(character_marks.calls == 3 && !strcmp(character_marks.ids[2], "shared") && character_marks.bits == UNRESOLVED_CHEAT);
    hit(CHEAT_BENEFIT_UNIT, 0xc);
    CHECK(character_marks.calls == 3 && !strcmp(character_marks.dir, "SAVEDATA04"));
    runtime_integrity_set_unit_character(NULL);
    end();
}

/* d... is a character's save record, e... an AI ally's, anything else unknown. */
static int fake_record_character(uint64_t record, char id[RUNTIME_INTEGRITY_ID]) {
    if (record == 0xd) {
        snprintf(id, RUNTIME_INTEGRITY_ID, "%s", "d0000000000000000000000000000000");
        return 1;
    }
    return record == 0xe ? 0 : -1;
}

/* A unit and a record each mark their own character once; an AI ally and the others' marks stay untouched, and a beneficiary
 * that cannot be told marks the shared scope as unresolved. The same save mounted again is not marked twice; another is. */
static void test_each_benefit_kind_marks_its_own_character(void) {
    begin("integrity-kinds", "CUSA10209");
    MountResult mounted;
    memset(&character_marks, 0, sizeof(character_marks));
    runtime_integrity_set_unit_character(fake_unit_character);
    runtime_integrity_set_record_character(fake_record_character);
    CHECK(mount_save(1, "SAVEDATA07", GUEST_CREATE_MODE, &mounted) == 0);
    unmount_save(&mounted);
    hit(CHEAT_BENEFIT_RECORD, 0xe);
    hit(CHEAT_BENEFIT_UNIT, 0xb);
    CHECK_MARKS(character_marks.calls == 0);
    hit(CHEAT_BENEFIT_RECORD, 0xd);
    CHECK_MARKS(character_marks.calls == 1 && character_marks.count == 1 && !strcmp(character_marks.ids[0], "d0000000000000000000000000000000"));
    hit(CHEAT_BENEFIT_UNIT, 0xa);
    CHECK_MARKS(character_marks.calls == 2 && character_marks.count == 2 && !strcmp(character_marks.ids[1], "a0000000000000000000000000000000"));
    hit(CHEAT_BENEFIT_RECORD, 0xd);
    hit(CHEAT_BENEFIT_UNIT, 0xa);
    CHECK_MARKS(character_marks.calls == 2 && character_marks.count == 2);
    hit(CHEAT_BENEFIT_RECORD, 0xf);
    CHECK_MARKS(character_marks.calls == 3 && !strcmp(character_marks.ids[2], "shared") && character_marks.bits == UNRESOLVED_CHEAT);

    CHECK(mount_save(1, "SAVEDATA07", MODE_RDONLY, &mounted) == 0);
    unmount_save(&mounted);
    hit(CHEAT_BENEFIT_RECORD, 0xd);
    hit(CHEAT_BENEFIT_UNIT, 0xa);
    CHECK_MARKS(character_marks.calls == 3 && character_marks.count == 3);
    CHECK(mount_save(1, "SAVEDATA08", GUEST_CREATE_MODE, &mounted) == 0);
    unmount_save(&mounted);
    hit(CHEAT_BENEFIT_UNIT, 0xa);
    CHECK_MARKS(character_marks.calls == 4 && character_marks.count == 4 && character_marks.bits == 1 &&
                !strcmp(character_marks.ids[3], "a0000000000000000000000000000000") && !strcmp(character_marks.dir, "SAVEDATA08"));
    runtime_integrity_set_record_character(NULL);
    runtime_integrity_set_unit_character(NULL);
    end();
}

/* DCP-N22GTM: an unattributed cheat is narrowed to the save's characters only after the game wrote that campaign save:
 * a read-only mount, a writable mount that changed nothing and a Boss Battle copy never settle it. */
static void test_written_campaign_save_settles_unattributed_cheats(void) {
    begin("integrity-settle", "CUSA10454");
    char save[1200], save_file[1300];
    save_dir_path(save, sizeof(save), "CUSA10454", "SAVEDATA00");
    snprintf(save_file, sizeof(save_file), "%s/SAVE0.DAT", save);
    MountResult mounted;
    memset(&settles, 0, sizeof(settles));
    runtime_savedata_set_campaign_written(runtime_integrity_campaign_written);

    CHECK(mount_save(1, "SAVEDATA00", GUEST_CREATE_MODE, &mounted) == 0);
    write_text(save_file, "first save");
    unmount_save(&mounted);
    CHECK(settles.calls == 1 && !strcmp(settles.title, "CUSA10454") && !strcmp(settles.dir, "SAVEDATA00"));

    CHECK(mount_save(1, "SAVEDATA00", MODE_RDONLY, &mounted) == 0);
    unmount_save(&mounted);
    CHECK(mount_save(1, "SAVEDATA00", 0, &mounted) == 0);
    unmount_save(&mounted);
    CHECK(settles.calls == 1);

    settles.fail = 1;
    CHECK(mount_save(1, "SAVEDATA00", 0, &mounted) == 0);
    write_text(save_file, "second save, longer");
    unmount_save(&mounted);
    CHECK(settles.calls == 2);
    settles.fail = 0;

    CHECK(runtime_savedata_isolate());
    CHECK(mount_save(1, "SAVEDATA00", 0, &mounted) == 0);
    char copy_file[1400];
    snprintf(copy_file, sizeof(copy_file), "%s/SAVE0.DAT", mounted_host);
    write_text(copy_file, "boss battle copy, written");
    unmount_save(&mounted);
    CHECK(settles.calls == 2);
    runtime_savedata_release();

    runtime_savedata_set_campaign_written(NULL);
    CHECK(mount_save(1, "SAVEDATA00", 0, &mounted) == 0);
    write_text(save_file, "no sink, no settle");
    unmount_save(&mounted);
    CHECK(settles.calls == 2);
    end();
}

/* A store that refused every attempt gets the missed cheats at the next save of that campaign, told that the save came
 * first; a save also lets the same identity be marked again, since a New Game can have taken it. */
static void test_refused_cheats_are_recorded_at_the_next_save(void) {
    begin("integrity-retry", "CUSA10454");
    char save[1200], save_file[1300];
    save_dir_path(save, sizeof(save), "CUSA10454", "SAVEDATA05");
    snprintf(save_file, sizeof(save_file), "%s/SAVE0.DAT", save);
    MountResult mounted;
    memset(&character_marks, 0, sizeof(character_marks));
    memset(&settles, 0, sizeof(settles));
    runtime_integrity_set_unit_character(fake_unit_character);
    runtime_savedata_set_campaign_written(runtime_integrity_campaign_written);

    character_marks.fail = 1;
    CHECK(mount_save(1, "SAVEDATA05", GUEST_CREATE_MODE, &mounted) == 0);
    for (int i = 0; i < 5; ++i) hit(CHEAT_BENEFIT_UNIT, 0xa);
    CHECK(character_marks.calls == 3 && character_marks.count == 0);
    hit(CHEAT_BENEFIT_UNIT, 0xc);
    CHECK(character_marks.calls == 3);
    write_text(save_file, "first save");
    unmount_save(&mounted);
    CHECK(character_marks.calls == 5 && character_marks.count == 0 && settles.calls == 1);

    character_marks.fail = 0;
    CHECK(mount_save(1, "SAVEDATA05", 0, &mounted) == 0);
    write_text(save_file, "second save, longer");
    unmount_save(&mounted);
    CHECK(character_marks.calls == 7 && character_marks.count == 2 && settles.calls == 2);
    CHECK(!strcmp(character_marks.ids[0], "a0000000000000000000000000000000") && !strcmp(character_marks.ids[1], "shared"));
    CHECK(character_marks.bits == (UNRESOLVED_CHEAT | 16u));

    hit(CHEAT_BENEFIT_UNIT, 0xa);
    hit(CHEAT_BENEFIT_UNIT, 0xa);
    CHECK(character_marks.calls == 8 && character_marks.count == 3 && character_marks.bits == 1);
    CHECK(mount_save(1, "SAVEDATA05", 0, &mounted) == 0);
    write_text(save_file, "third save, longer again");
    unmount_save(&mounted);
    hit(CHEAT_BENEFIT_UNIT, 0xa);
    CHECK(character_marks.calls == 9 && settles.calls == 3);

    runtime_integrity_recover();
    CHECK(recoveries == 1);
    runtime_savedata_set_campaign_written(NULL);
    runtime_integrity_set_unit_character(NULL);
    end();
}

#define CAMPAIGN_OLD "11111111111111111111111111111111"
#define CAMPAIGN_NEW "22222222222222222222222222222222"

/* The save a New Game was started over is not its own: every mark names the campaign that earned it, the same identity is
 * marked again in another campaign, and a cheat the store refused keeps the campaign it was used in. */
static void test_marks_belong_to_the_campaign_that_earned_them(void) {
    begin("integrity-campaign", "CUSA10454");
    char save[1200], save_file[1300];
    save_dir_path(save, sizeof(save), "CUSA10454", "SAVEDATA06");
    snprintf(save_file, sizeof(save_file), "%s/SAVE0.DAT", save);
    MountResult mounted;
    memset(&character_marks, 0, sizeof(character_marks));
    memset(&settles, 0, sizeof(settles));
    runtime_integrity_set_unit_character(fake_unit_character);
    CHECK(mount_save(1, "SAVEDATA06", GUEST_CREATE_MODE, &mounted) == 0);
    unmount_save(&mounted);

    live_campaign = CAMPAIGN_OLD;
    hit(CHEAT_BENEFIT_UNIT, 0xa);
    hit(CHEAT_BENEFIT_UNIT, 0xa);
    CHECK(character_marks.calls == 1 && !strcmp(character_marks.campaign, CAMPAIGN_OLD));
    live_campaign = CAMPAIGN_NEW;
    change_campaign();
    hit(CHEAT_BENEFIT_UNIT, 0xa);
    CHECK(character_marks.calls == 2 && character_marks.bits == 1 && !strcmp(character_marks.campaign, CAMPAIGN_NEW));

    /* Which character gained is unknown: only this PC's players can be it. */
    runtime_integrity_set_roster(fake_roster);
    roster_size = 2;
    hit(CHEAT_BENEFIT_UNIT, 0xc);
    CHECK(character_marks.calls == 3 && character_marks.bits == UNRESOLVED_CHEAT && character_marks.count == 4 &&
          !strcmp(character_marks.ids[2], "a0000000000000000000000000000000") &&
          !strcmp(character_marks.ids[3], "b0000000000000000000000000000000"));
    roster_size = 0;
    hit(CHEAT_BENEFIT_UNIT, 0xd);
    CHECK(character_marks.calls == 4 && !strcmp(character_marks.ids[4], "shared") && character_marks.bits == UNRESOLVED_CHEAT);
    runtime_integrity_set_roster(NULL);

    runtime_integrity_set_record_character(fake_unit_character);
    hit(CHEAT_BENEFIT_RECORD, 0xb);
    CHECK(character_marks.calls == 4);
    runtime_integrity_set_record_character(NULL);

    live_campaign = CAMPAIGN_OLD;
    character_marks.count = 0, character_marks.fail = 1;
    hit(CHEAT_BENEFIT_UNIT, 0xa);
    character_marks.fail = 0;
    live_campaign = CAMPAIGN_NEW;
    const int refused = character_marks.calls;
    const int recovered = recoveries;
    change_campaign();
    CHECK(character_marks.calls == refused + 1 && character_marks.count == 1 && recoveries == recovered + 1 &&
          !strcmp(character_marks.campaign, CAMPAIGN_OLD) && character_marks.bits == 17u);

    runtime_savedata_set_campaign_written(runtime_integrity_campaign_written);
    runtime_integrity_set_save_observers(before_save, after_save);
    CHECK(mount_save(1, "SAVEDATA06", 0, &mounted) == 0);
    write_text(save_file, "first save of the new campaign");
    unmount_save(&mounted);
    CHECK(befores == 1 && afters == 1 && settles.calls == 1 && settles_at_before == 0 && settles_at_after == 1);
    runtime_integrity_set_save_observers(NULL, NULL);
    runtime_savedata_set_campaign_written(NULL);
    runtime_integrity_set_unit_character(NULL);
    live_campaign = "";
    end();
}

/* The first New Game of a PC plays before any save is mounted: its cheats are kept for the save it creates. */
static void test_cheats_before_the_first_save_are_kept(void) {
    begin("integrity-first-save", "CUSA10454");
    char save[1200], save_file[1300];
    save_dir_path(save, sizeof(save), "CUSA10454", "SAVEDATA00");
    snprintf(save_file, sizeof(save_file), "%s/SAVE0.DAT", save);
    MountResult mounted;
    memset(&character_marks, 0, sizeof(character_marks));
    campaign_title[0] = campaign_dir[0] = 0; /* a process that mounted nothing yet */
    atomic_store(&campaign_generation, 0);
    CHECK(!runtime_savedata_campaign_marker());
    live_campaign = CAMPAIGN_NEW;
    runtime_integrity_set_unit_character(fake_unit_character);
    hit(CHEAT_BENEFIT_UNIT, 0xa);
    hit(CHEAT_BENEFIT_UNIT, 0xa);
    hit(CHEAT_BENEFIT_UNIT, 0xb);
    CHECK(character_marks.calls == 0);
    runtime_savedata_set_campaign_written(runtime_integrity_campaign_written);
    CHECK(mount_save(1, "SAVEDATA00", GUEST_CREATE_MODE, &mounted) == 0);
    write_text(save_file, "first save");
    unmount_save(&mounted);
    CHECK(character_marks.calls == 1 && character_marks.count == 1 && character_marks.bits == 17u &&
          !strcmp(character_marks.ids[0], "a0000000000000000000000000000000") &&
          !strcmp(character_marks.dir, "SAVEDATA00") && !strcmp(character_marks.campaign, CAMPAIGN_NEW));
    runtime_savedata_set_campaign_written(NULL);
    runtime_integrity_set_unit_character(NULL);
    live_campaign = "";
    end();
}

static int lines_with(const char *path, const char *text) {
    char line[512];
    int found = 0;
    FILE *file = fopen(path, "r");
    while (file && fgets(line, sizeof(line), file)) found += strstr(line, text) != NULL;
    if (file) fclose(file);
    return found;
}

/* DCP 2.2.0: the store is written by another thread, so a hit returns while a write is stopped half way. Its character
 * cannot rank from the hit on, the others keep their own integrity, and nothing is lost when the campaign changes. */
#define ALICE "a0000000000000000000000000000000"
#define BOB "b0000000000000000000000000000000"
static void test_a_hit_never_waits_for_the_store(void) {
    begin("integrity-busy", "CUSA10454");
    MountResult mounted;
    memset(&character_marks, 0, sizeof(character_marks));
    runtime_integrity_set_unit_character(fake_unit_character);
    CHECK(mount_save(1, "SAVEDATA09", GUEST_CREATE_MODE, &mounted) == 0);
    unmount_save(&mounted);
    live_campaign = CAMPAIGN_OLD;
    set_gate(1);
    runtime_integrity_cheat_benefit(CHEAT_BENEFIT_UNIT, 0xa);
    await_gate();
    CHECK(character_marks.calls == 0 && runtime_integrity_unwritten() == 1);
    CHECK(runtime_integrity_character_flags(ALICE) == 1 && runtime_integrity_character_flags("l" ALICE) == 1);
    CHECK(runtime_integrity_character_flags(BOB) == 0 && runtime_integrity_character_flags("l" BOB) == 0);
    for (int i = 0; i < 100; ++i) runtime_integrity_cheat_benefit(CHEAT_BENEFIT_UNIT, 0xa);
    runtime_integrity_cheat_benefit(CHEAT_BENEFIT_SHARED, 0);
    CHECK(runtime_integrity_unwritten() == 2 && runtime_integrity_character_flags(BOB) == 0);
    runtime_integrity_cheat_benefit(CHEAT_BENEFIT_UNIT, 0xc); /* one of this PC's players, not known which */
    CHECK(runtime_integrity_character_flags(BOB) == -1 && runtime_integrity_character_flags(ALICE) == 1);
    live_campaign = CAMPAIGN_NEW;
    runtime_integrity_campaign_changed();
    runtime_integrity_cheat_benefit(CHEAT_BENEFIT_UNIT, 0xa);
    CHECK(character_marks.calls == 0);
    set_gate(0);
    runtime_integrity_flush();
    CHECK(character_marks.calls == 3 && character_marks.count == 3 && !runtime_integrity_unwritten());
    CHECK(runtime_integrity_character_flags(ALICE) == 0); /* what the fake store answers: the mark is the store's from here */
    runtime_integrity_set_unit_character(NULL);
    live_campaign = "";
    end();
}

static void *save_campaign(void *unused) {
    (void)unused;
    runtime_integrity_campaign_written("CUSA10454", "SAVEDATA09");
    return NULL;
}

/* The autosave settles cheats on its own thread: a hit meanwhile returns too, and is recorded after the save. */
static void test_a_hit_never_waits_for_an_autosave(void) {
    begin("integrity-autosave", "CUSA10454");
    MountResult mounted;
    memset(&character_marks, 0, sizeof(character_marks));
    memset(&settles, 0, sizeof(settles));
    runtime_integrity_set_unit_character(fake_unit_character);
    CHECK(mount_save(1, "SAVEDATA09", GUEST_CREATE_MODE, &mounted) == 0);
    unmount_save(&mounted);
    set_gate(1);
    pthread_t saver;
    CHECK(!pthread_create(&saver, NULL, save_campaign, NULL));
    await_gate();
    runtime_integrity_cheat_benefit(CHEAT_BENEFIT_UNIT, 0xa);
    CHECK(settles.calls == 0 && character_marks.calls == 0 && runtime_integrity_character_flags(ALICE) == 1);
    set_gate(0);
    pthread_join(saver, NULL);
    runtime_integrity_flush();
    CHECK(settles.calls == 1 && character_marks.calls == 1 && character_marks.bits == 1 && !runtime_integrity_unwritten());
    runtime_integrity_set_unit_character(NULL);
    end();
}

/* The list is bounded. A cheat it has no room for leaves no trace to rank by: the whole session stops ranking, told once.
 * Last of the integrity tests, as that holds until the process ends. */
static void test_a_full_list_of_refused_cheats_stops_the_session(void) {
    begin("integrity-full", "CUSA10454");
    char log_path[1200], campaign[33];
    snprintf(log_path, sizeof(log_path), "%s/stdout.log", root_dir);
    MountResult mounted;
    memset(&character_marks, 0, sizeof(character_marks));
    runtime_integrity_set_unit_character(fake_unit_character);
    CHECK(mount_save(1, "SAVEDATA07", GUEST_CREATE_MODE, &mounted) == 0);
    unmount_save(&mounted);
    live_campaign = campaign;
    CHECK(!runtime_integrity_unwritten() && runtime_integrity_character_flags(BOB) == 0);
    for (int round = 0; round < 2; ++round) {
        character_marks.fail = 1;
        char *saved = capture_stdout_begin(log_path);
        for (int i = 0; i < 60; ++i) {
            snprintf(campaign, sizeof(campaign), "%032x", i + 1);
            hit(CHEAT_BENEFIT_UNIT, 0xa);
        }
        capture_stdout_end(saved);
        CHECK(lines_with(log_path, "no room to keep a cheat") == !round);
        character_marks.fail = 0;
        character_marks.calls = 0;
        change_campaign();
        CHECK(character_marks.calls == 16);
        CHECK(runtime_integrity_unwritten() == 1 && runtime_integrity_character_flags(BOB) == -1);
    }
    runtime_integrity_set_unit_character(NULL);
    live_campaign = "";
    end();
}

/* Read-write mounts report save activity and are the only ones whose files are tracked; a read-write mount keeps the
 * save busy only while its steps are recent or a save file is open. The journal is off by default (desktop). */
static void test_read_write_mounts_report_busy(void) {
    begin("busy", "CUSA10454");
    char save[1200], save_file[1300], other[1300], journal[1300];
    save_dir_path(save, sizeof(save), "CUSA10454", "SAVEDATA00");
    snprintf(save_file, sizeof(save_file), "%s/SAVE0.DAT", save);
    snprintf(journal, sizeof(journal), "%s.sce_sys/.dcp-journal", save);
    snprintf(other, sizeof(other), "%s/savedata/1/CUSA10454/SAVEDATA01/SAVE0.DAT", user_dir);

    CHECK(!runtime_savedata_journaling());
    CHECK(!runtime_savedata_busy() && !runtime_savedata_before_change(save_file));
    MountResult created;
    CHECK(mount_save(1, "SAVEDATA00", GUEST_CREATE_MODE, &created) == 0);
    CHECK(runtime_savedata_busy());
    CHECK(runtime_savedata_before_change(save_file) == 1);
    CHECK(!runtime_savedata_before_change(save) && !runtime_savedata_before_change(other));
    CHECK(!is_dir(journal));
    write_text(save_file, "saved");
    atomic_store(&save_activity_ms, monotonic_ms() - SAVE_SETTLE_MS - 1);
    CHECK(!runtime_savedata_busy());
    fake_save_writes = 1;
    CHECK(runtime_savedata_busy());
    fake_save_writes = 0;
    unmount_save(&created);
    CHECK(!runtime_savedata_busy() && !runtime_savedata_before_change(save_file));
    end();

    ((InitializeFn)guest("sceSaveDataInitialize3"))(NULL);
    MountResult loaded;
    CHECK(mount_save(1, "SAVEDATA00", MODE_RDONLY, &loaded) == 0 && loaded.status == 0);
    char text[32];
    CHECK(read_text(save_file, text, sizeof(text)) && !strcmp(text, "saved"));
    CHECK(!runtime_savedata_before_change(save_file) && !runtime_savedata_busy());
    unmount_save(&loaded);
    end();
}

/* The worker process ends without unmounting: the next one starts with no mounts. */
static void restart_worker(void) {
    memset(slots, 0, sizeof(slots));
    initialized = 0;
    ((InitializeFn)guest("sceSaveDataInitialize3"))(NULL);
}

/* With the journal on, files are still written in place (truncation, an empty file and rewrites are what the guest
 * wrote), a finished save commits at unmount, and a save stopped midway is put back at the next mount. */
static void test_journal_restores_a_stopped_save(void) {
    begin("journal", "CUSA10454");
    runtime_savedata_set_journal(1);
    char save[1200], save_file[1300], second[1300], created_file[1300], journal[1300], text[64];
    save_dir_path(save, sizeof(save), "CUSA10454", "SAVEDATA00");
    snprintf(save_file, sizeof(save_file), "%s/SAVE0.DAT", save);
    snprintf(second, sizeof(second), "%s/SAVE1.DAT", save);
    snprintf(created_file, sizeof(created_file), "%s/NEW.DAT", save);
    snprintf(journal, sizeof(journal), "%s.sce_sys/.dcp-journal", save);

    MountResult first;
    CHECK(mount_save(1, "SAVEDATA00", GUEST_CREATE_MODE, &first) == 0);
    CHECK(runtime_savedata_before_change(save_file) == 1 && is_dir(journal));
    write_text(save_file, "ONE");
    unmount_save(&first);
    CHECK(read_text(save_file, text, sizeof(text)) && !strcmp(text, "ONE") && !is_dir(journal));

    /* A finished save that truncates a file to nothing keeps it empty. */
    MountResult again;
    CHECK(mount_save(1, "SAVEDATA00", 0, &again) == 0);
    CHECK(runtime_savedata_before_change(save_file) == 1);
    write_text(save_file, "");
    unmount_save(&again);
    CHECK(read_text(save_file, text, sizeof(text)) && !text[0] && !is_dir(journal));
    write_text(save_file, "GOOD");
    write_text(second, "KEEP");

    /* Stopped mid-save: two files rewritten (one twice), one created, then the process ends. */
    MountResult stopped;
    CHECK(mount_save(1, "SAVEDATA00", 0, &stopped) == 0);
    CHECK(runtime_savedata_before_change(save_file) == 1);
    write_text(save_file, "HALF");
    CHECK(runtime_savedata_before_change(save_file) == 1);
    write_text(save_file, "HALF AGAIN");
    CHECK(runtime_savedata_before_change(second) == 1);
    write_text(second, "");
    CHECK(runtime_savedata_before_change(created_file) == 1);
    write_text(created_file, "PARTIAL");
    restart_worker();
    CHECK(read_text(save_file, text, sizeof(text)) && !strcmp(text, "HALF AGAIN"));
    MountResult restored;
    CHECK(mount_save(1, "SAVEDATA00", MODE_RDONLY, &restored) == 0);
    CHECK(read_text(save_file, text, sizeof(text)) && !strcmp(text, "GOOD"));
    CHECK(read_text(second, text, sizeof(text)) && !strcmp(text, "KEEP"));
    CHECK(!is_file(created_file) && !is_dir(journal));
    unmount_save(&restored);

    /* A journal entry that leaves the save is never followed; a torn last line is ignored. */
    char index[1400], outside[1300];
    snprintf(outside, sizeof(outside), "%s/escape.txt", user_dir);
    write_text(outside, "outside");
    tree_mkdir(journal);
    snprintf(index, sizeof(index), "%s/index", journal);
    write_text(index, "n 00000000 ../../../../../escape.txt\nn 00000001 /abs\nb 0000");
    MountResult guarded;
    CHECK(mount_save(1, "SAVEDATA00", 0, &guarded) == 0);
    CHECK(read_text(outside, text, sizeof(text)) && !strcmp(text, "outside") && !is_dir(journal));
    CHECK(read_text(save_file, text, sizeof(text)) && !strcmp(text, "GOOD"));
    unmount_save(&guarded);
    runtime_savedata_set_journal(0);
    end();
}

/* A committed save is never rolled back, even when the commit stopped after removing the index; a file still open at
 * unmount is synced before the commit; a second descriptor to one file keeps the first backup; a cut-short or forged
 * index line is never followed; a directory the stopped save created goes; the launcher's recovery is the same. */
static void test_journal_commit_and_recovery_order(void) {
    begin("journal-order", "CUSA10454");
    runtime_savedata_set_journal(1);
    char save[1200], meta[1300], save_file[1300], made_dir[1300], journal[1300], index[1400], bak[1500], text[64];
    save_dir_path(save, sizeof(save), "CUSA10454", "SAVEDATA00");
    snprintf(meta, sizeof(meta), "%s.sce_sys", save);
    snprintf(save_file, sizeof(save_file), "%s/SAVE0.DAT", save);
    snprintf(made_dir, sizeof(made_dir), "%s/EXTRA", save);
    snprintf(journal, sizeof(journal), "%s/.dcp-journal", meta);
    snprintf(index, sizeof(index), "%s/index", journal);

    MountResult created;
    CHECK(mount_save(1, "SAVEDATA00", GUEST_CREATE_MODE, &created) == 0);
    write_text(save_file, "OLD");
    unmount_save(&created);

    saves_synced = 0;
    MountResult finished;
    CHECK(mount_save(1, "SAVEDATA00", 0, &finished) == 0);
    CHECK(runtime_savedata_before_change(save_file) == 1);
    write_text(save_file, "NEW");
    unmount_save(&finished);
    CHECK(saves_synced == 1 && !is_dir(journal));
    restart_worker();
    MountResult reread;
    CHECK(mount_save(1, "SAVEDATA00", MODE_RDONLY, &reread) == 0);
    CHECK(read_text(save_file, text, sizeof(text)) && !strcmp(text, "NEW"));
    unmount_save(&reread);

    /* The commit stopped after the index went: the backups left behind are never read. */
    tree_mkdir(journal);
    snprintf(bak, sizeof(bak), "%s/%08x.bak", journal, (unsigned)save_journal_hash("SAVE0.DAT"));
    write_text(bak, "OLD");
    MountResult after_commit;
    CHECK(mount_save(1, "SAVEDATA00", 0, &after_commit) == 0);
    CHECK(read_text(save_file, text, sizeof(text)) && !strcmp(text, "NEW") && !is_dir(journal));
    unmount_save(&after_commit);

    /* Two descriptors to one file and a created directory, stopped mid-save. */
    MountResult stopped;
    CHECK(mount_save(1, "SAVEDATA00", 0, &stopped) == 0);
    CHECK(runtime_savedata_before_change(save_file) == 1);
    write_text(save_file, "FIRST HANDLE");
    CHECK(runtime_savedata_before_change(save_file) == 1);
    write_text(save_file, "SECOND HANDLE");
    CHECK(runtime_savedata_before_change(made_dir) == 1);
    tree_mkdir(made_dir);
    FILE *f = fopen(index, "ab");
    CHECK(f != NULL);
    if (f) {
        fprintf(f, "b %08x SAVE1.DAT\nb %08x SAVE0", (unsigned)save_journal_hash("OTHER.DAT"),
                (unsigned)save_journal_hash("SAVE0"));
        fclose(f);
    }
    restart_worker();
    MountResult restored;
    CHECK(mount_save(1, "SAVEDATA00", MODE_RDONLY, &restored) == 0);
    CHECK(read_text(save_file, text, sizeof(text)) && !strcmp(text, "NEW"));
    CHECK(!is_dir(made_dir) && !is_dir(journal));
    unmount_save(&restored);

    /* The launcher's Saves page recovers with the same function, before any mount. */
    MountResult launcher_case;
    CHECK(mount_save(1, "SAVEDATA00", 0, &launcher_case) == 0);
    CHECK(runtime_savedata_before_change(save_file) == 1);
    write_text(save_file, "TORN");
    restart_worker();
    int restored_files = -1;
    CHECK(save_journal_pending(meta) && save_journal_recover(save, meta, &restored_files) == 0 && restored_files == 1);
    CHECK(read_text(save_file, text, sizeof(text)) && !strcmp(text, "NEW") && !save_journal_pending(meta));
    CHECK(save_journal_recover(save, meta, &restored_files) == -1 && restored_files == 0);
    runtime_savedata_set_journal(0);
    end();
}

int main(void) {
    test_cheat_use_marks_only_the_campaign_save();
    const int before_benefits = failures;
    test_cheat_use_marks_the_party_characters();
    test_cheat_marks_only_its_beneficiary();
    test_each_benefit_kind_marks_its_own_character();
    printf("GROUP|runtime-integrity-benefits|%s\n", failures == before_benefits ? "PASS" : "FAIL");
    test_written_campaign_save_settles_unattributed_cheats();
    test_refused_cheats_are_recorded_at_the_next_save();
    test_marks_belong_to_the_campaign_that_earned_them();
    test_cheats_before_the_first_save_are_kept();
    const int before_threads = failures;
    test_a_hit_never_waits_for_the_store();
    test_a_hit_never_waits_for_an_autosave();
    test_a_full_list_of_refused_cheats_stops_the_session();
    printf("GROUP|runtime-integrity-threads|%s\n", failures == before_threads ? "PASS" : "FAIL");
    test_read_write_mounts_report_busy();
    test_journal_restores_a_stopped_save();
    test_journal_commit_and_recovery_order();
    test_missing_save_is_not_found_for_every_title();
    test_other_names_and_modes_are_not_found();
    test_guest_create_mount_then_existing_load();
    test_existing_save_is_not_recreated();
    test_create_failure_propagates();
    test_failed_mount_is_logged_without_changing_the_result();
    test_missing_save_enters_the_guest_create_step();
    test_finished_create_continues_through_the_successful_load_path();
    test_failed_create_does_not_continue();
    test_existing_save_runs_no_compatibility_behavior();
    test_other_errors_keep_the_question();
    test_records_are_explicit_per_build();
    test_each_listed_build_installs_its_own_record();
    test_wrong_original_bytes_reject_installation();
    test_us_and_other_builds_get_no_hook();
    test_a_build_never_uses_another_builds_record();
    test_boss_battle_isolation_keeps_the_campaign_save();
    printf("savedata tests: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
