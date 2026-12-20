#include "runtime_integrity.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "runtime.h"
#include "runtime_cheats.h"

/* launcher/character_integrity.h */
int dcp_session_integrity_flags(const char *user_dir, const char *title_id, const char *save_dir);
int dcp_character_integrity_mark(const char *user_dir, const char *title_id, const char *save_dir,
                                   const char *const *scopes, int count, unsigned bits);
int dcp_live_campaign(char *generation, size_t size);
int dcp_character_integrity_mark_in(const char *user_dir, const char *title_id, const char *save_dir, const char *generation,
                                    const char *const *scopes, int count, unsigned bits);
int dcp_character_integrity(const char *user_dir, const char *title_id, const char *save_dir, const char *character);
int dcp_character_integrity_same(const char *user_dir, const char *title_id, const char *save_dir, const char *scope,
                                 const char *character);
int dcp_character_integrity_settle(const char *user_dir, const char *title_id, const char *save_dir);
int dcp_character_integrity_recover(const char *user_dir);

#define CHEAT_USED 1u
#define UNRESOLVED 8u /* character_integrity.h kIntegrityUnresolved */
#define AFTER_SAVE 16u /* kIntegrityAwaitingSave: recorded after the game saved */
#define MARK_ATTEMPTS 3
#define SHARED_SCOPE "shared"
#define MARKED_MAX 16
#define BATCH_MAX (RUNTIME_INTEGRITY_ROSTER + 1)

/* A gameplay thread only takes `lock`, which is never held over file access. The store is written under `store_lock`, taken
 * first, by the writer thread, the game's save thread and the process exit. */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER, store_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t work = PTHREAD_COND_INITIALIZER;
static int writer_started, campaign_moved;
static unsigned settled, failed_generation, failures;
static _Atomic(RuntimeIntegrityRoster) roster_source;
static _Atomic(RuntimeIntegrityUnitCharacter) unit_source, record_source;
static void (*_Atomic before_settle)(void);
static void (*_Atomic after_settle)(void);
/* The scopes and bits already in the store for the current save generation and campaign, so each is written once. */
static unsigned marked_generation;
static char marked_campaign[RUNTIME_INTEGRITY_ID];
static struct {
    char scope[RUNTIME_INTEGRITY_ID];
    unsigned bits;
} marked[MARKED_MAX];
static int marked_count;
/* Cheats the store does not hold yet. Until it does they count in every integrity this process reads. */
typedef struct {
    char title[16], dir[33], campaign[RUNTIME_INTEGRITY_ID], scope[RUNTIME_INTEGRITY_ID];
    unsigned bits, generation;
    int wanted; /* the writer has to try it; else it waits for the next hit, save or campaign */
    int saved;  /* the game saved since */
} Waiting;
static Waiting waiting[MARKED_MAX];
static int waiting_count, waiting_overflowed;

void runtime_integrity_set_roster(RuntimeIntegrityRoster roster) {
    atomic_store(&roster_source, roster);
}

void runtime_integrity_set_unit_character(RuntimeIntegrityUnitCharacter character) {
    atomic_store(&unit_source, character);
}

void runtime_integrity_set_record_character(RuntimeIntegrityUnitCharacter character) {
    atomic_store(&record_source, character);
}

void runtime_integrity_set_save_observers(void (*before)(void), void (*after)(void)) {
    atomic_store(&before_settle, before);
    atomic_store(&after_settle, after);
}

static int record_marks(const char *title, const char *dir, const char *campaign, const char *const *scopes, int count,
                        unsigned bits) {
    const char *user = runtime_file_user_dir();
    return campaign[0] ? dcp_character_integrity_mark_in(user, title, dir, campaign, scopes, count, bits)
                       : dcp_character_integrity_mark(user, title, dir, scopes, count, bits);
}

static int already_marked(const char *scope, unsigned bits) {
    for (int i = 0; i < marked_count; ++i)
        if (!strcmp(marked[i].scope, scope) && (marked[i].bits & bits) == bits) return 1;
    return 0;
}

static int same_save(const Waiting *item, const char *title, const char *dir) {
    return !item->dir[0] || (!strcmp(item->title, title) && !strcmp(item->dir, dir));
}

static void enqueue(const char *title, const char *dir, const char *campaign, unsigned generation, const char *scope, unsigned bits) {
    const int wanted = dir[0] && settled != generation;
    for (int i = 0; i < waiting_count; ++i) {
        Waiting *item = &waiting[i];
        if (strcmp(item->scope, scope) || strcmp(item->title, title) || strcmp(item->dir, dir) || strcmp(item->campaign, campaign))
            continue;
        item->bits |= bits;
        item->generation = generation;
        item->wanted |= wanted;
        return;
    }
    if (waiting_count == MARKED_MAX) {
        if (!waiting_overflowed)
            printf("Character integrity: no room to keep a cheat that could not be recorded for %s/%s; this session no longer "
                   "ranks\n", title, dir);
        waiting_overflowed = 1;
        return;
    }
    Waiting *item = &waiting[waiting_count++];
    memset(item, 0, sizeof(*item));
    snprintf(item->title, sizeof(item->title), "%s", title);
    snprintf(item->dir, sizeof(item->dir), "%s", dir);
    snprintf(item->campaign, sizeof(item->campaign), "%s", campaign);
    snprintf(item->scope, sizeof(item->scope), "%s", scope);
    item->bits = bits;
    item->generation = generation;
    item->wanted = wanted;
}

static void note_written(const Waiting *batch, int count) {
    failures = 0;
    if (settled == batch[0].generation) settled = 0;
    if (marked_generation != batch[0].generation || strcmp(marked_campaign, batch[0].campaign)) return;
    for (int i = 0; i < count && marked_count < MARKED_MAX; ++i) {
        snprintf(marked[marked_count].scope, RUNTIME_INTEGRITY_ID, "%s", batch[i].scope);
        marked[marked_count++].bits = batch[i].bits;
    }
}

static void note_failure(const Waiting *item) {
    if (failed_generation != item->generation) failures = 0;
    failed_generation = item->generation;
    if (settled == item->generation || ++failures < MARK_ATTEMPTS) return;
    settled = item->generation;
    printf("Character integrity: could not record cheat use for %s/%s\n", item->title, item->dir);
}

static void tell_written(const Waiting *item, const char *title, const char *dir) {
    if (item->saved)
        printf("Character integrity: a cheat that could not be recorded earlier is now recorded for %s/%s\n", title, dir);
    else if (item->bits & UNRESOLVED)
        printf("Character integrity: gameplay cheats used by a character that could not be told in %s/%s; its "
               "characters without marks of their own read as unknown\n", title, dir);
    else
        printf("Character integrity: gameplay cheats used: %s %.8s of %s/%s\n",
               strcmp(item->scope, SHARED_SCOPE) ? "character" : "shared resources", item->scope, title, dir);
}

/* Takes the cheats the writer has to try next that one call can record. They stay waiting until the store holds them. */
static int next_batch(Waiting batch[BATCH_MAX]) {
    int count = 0;
    for (int i = 0; i < waiting_count && count < BATCH_MAX; ++i) {
        Waiting *item = &waiting[i];
        if (!item->wanted) continue;
        if (count && (strcmp(item->title, batch[0].title) || strcmp(item->dir, batch[0].dir) || item->bits != batch[0].bits ||
                      strcmp(item->campaign, batch[0].campaign) || item->saved != batch[0].saved)) continue;
        item->wanted = 0;
        batch[count++] = *item;
    }
    return count;
}

/* A hit can add bits to a cheat while it is written: only what was written leaves the list. */
static void forget(const Waiting *done) {
    for (int i = 0; i < waiting_count; ++i) {
        Waiting *item = &waiting[i];
        if (strcmp(item->scope, done->scope) || strcmp(item->title, done->title) || strcmp(item->dir, done->dir) ||
            strcmp(item->campaign, done->campaign)) continue;
        item->bits &= ~done->bits;
        if (!item->bits) *item = waiting[--waiting_count];
        return;
    }
}

/* Under store_lock. `title` and `dir` name the save a cheat from before the first one goes to. */
static void write_waiting(const char *title, const char *dir) {
    Waiting batch[BATCH_MAX];
    for (;;) {
        pthread_mutex_lock(&lock);
        const int count = next_batch(batch);
        pthread_mutex_unlock(&lock);
        if (!count) return;
        const char *scopes[BATCH_MAX];
        for (int i = 0; i < count; ++i) scopes[i] = batch[i].scope;
        const char *to_title = batch[0].dir[0] ? batch[0].title : title, *to_dir = batch[0].dir[0] ? batch[0].dir : dir;
        const int written = record_marks(to_title, to_dir, batch[0].campaign, scopes, count,
                                         batch[0].bits | (batch[0].saved ? AFTER_SAVE : 0));
        pthread_mutex_lock(&lock);
        for (int i = 0; i < count && written; ++i) forget(&batch[i]);
        if (written) note_written(batch, count);
        else note_failure(&batch[0]);
        pthread_mutex_unlock(&lock);
        for (int i = 0; i < count && written; ++i) tell_written(&batch[i], to_title, to_dir);
    }
}

static void want_all(const char *title, const char *dir) {
    pthread_mutex_lock(&lock);
    for (int i = 0; i < waiting_count; ++i)
        if (same_save(&waiting[i], title, dir)) waiting[i].wanted = waiting[i].saved = 1;
    pthread_mutex_unlock(&lock);
}

static void write_now(void) {
    char title[16] = "", dir[33] = "";
    pthread_mutex_lock(&store_lock);
    pthread_mutex_lock(&lock);
    const int moved = campaign_moved;
    campaign_moved = 0;
    pthread_mutex_unlock(&lock);
    const int mounted = runtime_savedata_campaign(title, sizeof(title), dir, sizeof(dir)) != 0;
    if (moved && mounted) want_all(title, dir);
    write_waiting(title, dir);
    if (moved) runtime_integrity_recover();
    pthread_mutex_unlock(&store_lock);
    void (*after)(void) = atomic_load(&after_settle);
    if (moved && after) after();
}

static int has_work(void) {
    int wanted = campaign_moved;
    for (int i = 0; i < waiting_count; ++i) wanted |= waiting[i].wanted;
    return wanted;
}

static void *write_when_wanted(void *unused) {
    (void)unused;
    for (;;) {
        pthread_mutex_lock(&lock);
        while (!has_work()) pthread_cond_wait(&work, &lock);
        pthread_mutex_unlock(&lock);
        write_now();
    }
    return NULL;
}

/* The game leaves through _exit on every path, so a cheat cannot wait for a later save to be written. Called without `lock`. */
static void wake_writer(void) {
    pthread_mutex_lock(&lock);
    const int wanted = has_work();
    if (wanted && !writer_started) {
        pthread_t writer;
        writer_started = !pthread_create(&writer, NULL, write_when_wanted, NULL);
        if (writer_started) pthread_detach(writer);
    }
    const int running = writer_started;
    if (wanted && running) pthread_cond_signal(&work);
    pthread_mutex_unlock(&lock);
    if (wanted && !running) write_now();
}

void runtime_integrity_flush(void) {
    write_now();
}

void runtime_integrity_finish(void) {
    pthread_mutex_lock(&lock);
    for (int i = 0; i < waiting_count; ++i) waiting[i].wanted = waiting[i].dir[0] != 0;
    pthread_mutex_unlock(&lock);
    write_now();
}

int runtime_integrity_unwritten(void) {
    pthread_mutex_lock(&lock);
    const int count = waiting_count + waiting_overflowed;
    pthread_mutex_unlock(&lock);
    return count;
}

static void mark_scopes(const char *title, const char *dir, const char *campaign, unsigned generation,
                        char scopes[][RUNTIME_INTEGRITY_ID], int count, unsigned bits) {
    if (marked_generation != generation || strcmp(marked_campaign, campaign)) {
        marked_generation = generation;
        snprintf(marked_campaign, sizeof(marked_campaign), "%s", campaign);
        marked_count = 0;
    }
    for (int i = 0; i < count; ++i)
        if (!already_marked(scopes[i], bits)) enqueue(title, dir, campaign, generation, scopes[i], bits);
}

/* What the cheat benefited, as scopes; 0 when only the session is touched (an AI ally, an enemy), -1 when it cannot be
 * told, which marks the shared scope unresolved (unknown for every character without marks of its own). */
static int benefit_scopes(int benefit, uint64_t unit, char scopes[][RUNTIME_INTEGRITY_ID]) {
    if (benefit == CHEAT_BENEFIT_SHARED) {
        snprintf(scopes[0], RUNTIME_INTEGRITY_ID, "%s", SHARED_SCOPE);
        return 1;
    }
    if (benefit == CHEAT_BENEFIT_UNIT || benefit == CHEAT_BENEFIT_RECORD) {
        const RuntimeIntegrityUnitCharacter character = atomic_load(benefit == CHEAT_BENEFIT_UNIT ? &unit_source : &record_source);
        return character ? character(unit, scopes[0]) : -1;
    }
    const RuntimeIntegrityRoster roster = atomic_load(&roster_source);
    const int count = roster ? roster(scopes) : 0;
    return count > 0 ? count : -1;
}

/* The first New Game on this PC, before the game creates its save. */
static void keep_for_first_save(int benefit, uint64_t unit) {
    char campaign[RUNTIME_INTEGRITY_ID] = "", scopes[RUNTIME_INTEGRITY_ROSTER][RUNTIME_INTEGRITY_ID];
    if (runtime_savedata_isolated() || !dcp_live_campaign(campaign, sizeof(campaign))) return;
    pthread_mutex_lock(&lock);
    const int count = benefit_scopes(benefit, unit, scopes);
    for (int i = 0; i < count; ++i) enqueue("", "", campaign, 0, scopes[i], CHEAT_USED);
    if (count < 0) enqueue("", "", campaign, 0, SHARED_SCOPE, CHEAT_USED | UNRESOLVED);
    pthread_mutex_unlock(&lock);
}

void runtime_integrity_cheat_benefit(int benefit, uint64_t unit) {
    const unsigned marker = runtime_savedata_campaign_marker();
    if (!marker) {
        keep_for_first_save(benefit, unit);
        return;
    }
    pthread_mutex_lock(&lock);
    char title[16], dir[33];
    const unsigned generation = runtime_savedata_campaign(title, sizeof(title), dir, sizeof(dir));
    if (generation == marker && runtime_savedata_campaign_marker() == generation) {
        char scopes[RUNTIME_INTEGRITY_ROSTER][RUNTIME_INTEGRITY_ID], campaign[RUNTIME_INTEGRITY_ID] = "";
        const int playing = dcp_live_campaign(campaign, sizeof(campaign));
        const int count = benefit_scopes(benefit, unit, scopes);
        /* One of the local players of a known campaign, if not which. */
        const int possible = count < 0 && playing ? benefit_scopes(CHEAT_BENEFIT_PARTY, 0, scopes) : 0;
        if (count > 0) {
            mark_scopes(title, dir, campaign, generation, scopes, count, CHEAT_USED);
        } else if (possible > 0) {
            mark_scopes(title, dir, campaign, generation, scopes, possible, CHEAT_USED | UNRESOLVED);
        } else if (count < 0) {
            char shared[1][RUNTIME_INTEGRITY_ID] = {SHARED_SCOPE};
            mark_scopes(title, dir, campaign, generation, shared, 1, CHEAT_USED | UNRESOLVED);
        }
    }
    pthread_mutex_unlock(&lock);
    wake_writer();
}

void runtime_integrity_cheat_used(void) {
    runtime_integrity_cheat_benefit(CHEAT_BENEFIT_PARTY, 0);
}

void runtime_integrity_campaign_written(const char *title, const char *dir) {
    if (!title || !dir) return;
    void (*before)(void) = atomic_load(&before_settle);
    void (*after)(void) = atomic_load(&after_settle);
    if (before) before();
    pthread_mutex_lock(&store_lock);
    want_all(title, dir);
    write_waiting(title, dir);
    pthread_mutex_lock(&lock);
    marked_count = 0; /* the same game identity can be another character after this save */
    pthread_mutex_unlock(&lock);
    if (!dcp_character_integrity_settle(runtime_file_user_dir(), title, dir))
        printf("Character integrity: an unattributed cheat in %s/%s stays as it is until a later save\n", title, dir);
    pthread_mutex_unlock(&store_lock);
    if (after) after();
}

void runtime_integrity_campaign_changed(void) {
    pthread_mutex_lock(&lock);
    marked_count = 0;
    campaign_moved = 1;
    pthread_mutex_unlock(&lock);
    wake_writer();
}

void runtime_integrity_recover(void) {
    if (!dcp_character_integrity_recover(runtime_file_user_dir()))
        puts("Character integrity: a cheat of the last session could not be settled; it stays until a later save");
}

static int merge_integrity(int a, int b) {
    if (a > 0 || b > 0) return (a > 0 ? a : 0) | (b > 0 ? b : 0);
    return a < 0 || b < 0 ? -1 : 0;
}

/* What the unwritten cheats of the save say about `character`, or about the whole save when NULL. */
static int unwritten_integrity(const char *title, const char *dir, const char *character) {
    Waiting items[MARKED_MAX];
    pthread_mutex_lock(&lock);
    const int count = waiting_count;
    memcpy(items, waiting, sizeof(*items) * (size_t)count);
    int flags = waiting_overflowed ? -1 : 0;
    pthread_mutex_unlock(&lock);
    for (int i = 0; i < count; ++i) {
        if (!same_save(&items[i], title, dir)) continue;
        if (!character) {
            flags = merge_integrity(flags, CHEAT_USED);
            continue;
        }
        const int shared = !strcmp(items[i].scope, SHARED_SCOPE);
        if (shared && !(items[i].bits & UNRESOLVED)) continue;
        const int reached = shared ? -1 : !strcmp(items[i].scope, character) ? 1
                            : dcp_character_integrity_same(runtime_file_user_dir(), title, dir, items[i].scope, character);
        if (reached) flags = merge_integrity(flags, reached < 0 || (items[i].bits & UNRESOLVED) ? -1 : (int)CHEAT_USED);
    }
    return flags;
}

/* The unwritten cheats are read first: one written in between is then in the store. */
int runtime_integrity_session_flags(void) {
    char title[16], dir[33];
    const int mounted = runtime_savedata_campaign(title, sizeof(title), dir, sizeof(dir)) != 0;
    const char *installed = mounted ? NULL : runtime_savedata_title();
    if (!mounted && !installed) return -1;
    const int unwritten = mounted ? unwritten_integrity(title, dir, NULL) : unwritten_integrity(installed, "", NULL);
    return merge_integrity(unwritten, dcp_session_integrity_flags(runtime_file_user_dir(), mounted ? title : installed, mounted ? dir : NULL));
}

int runtime_integrity_character_flags(const char *character) {
    char title[16], dir[33];
    if (!character || !runtime_savedata_campaign(title, sizeof(title), dir, sizeof(dir))) return -1;
    const int unwritten = unwritten_integrity(title, dir, character);
    return merge_integrity(unwritten, dcp_character_integrity(runtime_file_user_dir(), title, dir, character));
}
