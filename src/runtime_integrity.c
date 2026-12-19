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
int dcp_character_integrity_settle(const char *user_dir, const char *title_id, const char *save_dir);
int dcp_character_integrity_recover(const char *user_dir);

#define CHEAT_USED 1u
#define UNRESOLVED 8u /* character_integrity.h kIntegrityUnresolved */
#define AFTER_SAVE 16u /* kIntegrityAwaitingSave: recorded after the game saved */
#define MARK_ATTEMPTS 3
#define SHARED_SCOPE "shared"
#define MARKED_MAX 16

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static atomic_uint settled;
static unsigned failed_generation, failures;
static _Atomic(RuntimeIntegrityRoster) roster_source;
static _Atomic(RuntimeIntegrityUnitCharacter) unit_source, record_source;
static void (*_Atomic before_settle)(void);
static void (*_Atomic after_settle)(void);
/* The scopes and bits already marked for the current save generation and campaign, so each is written once. */
static unsigned marked_generation;
static char marked_campaign[RUNTIME_INTEGRITY_ID];
static struct {
    char scope[RUNTIME_INTEGRITY_ID];
    unsigned bits;
} marked[MARKED_MAX];
static int marked_count;
/* Cheats the store could not take, for the next time the game saves. */
static struct {
    char title[16], dir[33], campaign[RUNTIME_INTEGRITY_ID], scope[RUNTIME_INTEGRITY_ID];
    unsigned bits;
} missed[MARKED_MAX];
static int missed_count;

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

static void note_failure(const char *title, const char *dir, unsigned generation) {
    if (failed_generation != generation) failures = 0;
    failed_generation = generation;
    if (++failures >= MARK_ATTEMPTS) {
        atomic_store_explicit(&settled, generation, memory_order_release);
        printf("Character integrity: could not record cheat use for %s/%s\n", title, dir);
    }
}

static void remember(const char *title, const char *dir, const char *campaign, const char *scope, unsigned bits) {
    for (int i = 0; i < missed_count; ++i) {
        if (strcmp(missed[i].scope, scope) || strcmp(missed[i].title, title) || strcmp(missed[i].dir, dir) ||
            strcmp(missed[i].campaign, campaign)) continue;
        missed[i].bits |= bits;
        return;
    }
    if (missed_count == MARKED_MAX) {
        printf("Character integrity: no room to keep a cheat that could not be recorded for %s/%s\n", title, dir);
        return;
    }
    snprintf(missed[missed_count].title, sizeof(missed[0].title), "%s", title);
    snprintf(missed[missed_count].dir, sizeof(missed[0].dir), "%s", dir);
    snprintf(missed[missed_count].campaign, sizeof(missed[0].campaign), "%s", campaign);
    snprintf(missed[missed_count].scope, sizeof(missed[0].scope), "%s", scope);
    missed[missed_count++].bits = bits;
}

static void retry_missed(const char *title, const char *dir) {
    int kept = 0;
    for (int i = 0; i < missed_count; ++i) {
        const char *scope = missed[i].scope;
        const int here = !missed[i].dir[0] || (!strcmp(missed[i].title, title) && !strcmp(missed[i].dir, dir));
        if (here && record_marks(title, dir, missed[i].campaign, &scope, 1, missed[i].bits | AFTER_SAVE)) {
            printf("Character integrity: a cheat that could not be recorded earlier is now recorded for %s/%s\n", title, dir);
            atomic_store_explicit(&settled, 0, memory_order_release);
            failures = 0;
            continue;
        }
        if (kept != i) missed[kept] = missed[i];
        ++kept;
    }
    missed_count = kept;
}

static void mark_scopes(const char *title, const char *dir, const char *campaign, unsigned generation,
                        char scopes[][RUNTIME_INTEGRITY_ID], int count, unsigned bits) {
    if (marked_generation != generation || strcmp(marked_campaign, campaign)) {
        marked_generation = generation;
        snprintf(marked_campaign, sizeof(marked_campaign), "%s", campaign);
        marked_count = 0;
    }
    const char *fresh[RUNTIME_INTEGRITY_ROSTER + 1];
    int new_count = 0;
    for (int i = 0; i < count && new_count < RUNTIME_INTEGRITY_ROSTER + 1; ++i)
        if (!already_marked(scopes[i], bits)) fresh[new_count++] = scopes[i];
    if (!new_count) return;
    const int refused = atomic_load_explicit(&settled, memory_order_acquire) == generation;
    if (refused || !record_marks(title, dir, campaign, fresh, new_count, bits)) {
        for (int i = 0; i < new_count; ++i) remember(title, dir, campaign, fresh[i], bits);
        if (!refused) note_failure(title, dir, generation);
        return;
    }
    failures = 0;
    for (int i = 0; i < new_count && marked_count < MARKED_MAX; ++i) {
        snprintf(marked[marked_count].scope, RUNTIME_INTEGRITY_ID, "%s", fresh[i]);
        marked[marked_count++].bits = bits;
        if (bits & UNRESOLVED)
            printf("Character integrity: gameplay cheats used by a character that could not be told in %s/%s; its "
                   "characters without marks of their own read as unknown\n", title, dir);
        else
            printf("Character integrity: gameplay cheats used: %s %.8s of %s/%s\n",
                   strcmp(fresh[i], SHARED_SCOPE) ? "character" : "shared resources", fresh[i], title, dir);
    }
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
    for (int i = 0; i < count; ++i) remember("", "", campaign, scopes[i], CHEAT_USED);
    if (count < 0) remember("", "", campaign, SHARED_SCOPE, CHEAT_USED | UNRESOLVED);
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
}

void runtime_integrity_cheat_used(void) {
    runtime_integrity_cheat_benefit(CHEAT_BENEFIT_PARTY, 0);
}

void runtime_integrity_campaign_written(const char *title, const char *dir) {
    if (!title || !dir) return;
    void (*before)(void) = atomic_load(&before_settle);
    void (*after)(void) = atomic_load(&after_settle);
    if (before) before();
    pthread_mutex_lock(&lock);
    retry_missed(title, dir);
    marked_count = 0; /* the same game identity can be another character after this save */
    if (!dcp_character_integrity_settle(runtime_file_user_dir(), title, dir))
        printf("Character integrity: an unattributed cheat in %s/%s stays as it is until a later save\n", title, dir);
    pthread_mutex_unlock(&lock);
    if (after) after();
}

void runtime_integrity_campaign_changed(void) {
    char title[16], dir[33];
    pthread_mutex_lock(&lock);
    if (missed_count && runtime_savedata_campaign(title, sizeof(title), dir, sizeof(dir))) retry_missed(title, dir);
    marked_count = 0;
    pthread_mutex_unlock(&lock);
    runtime_integrity_recover();
}

void runtime_integrity_recover(void) {
    if (!dcp_character_integrity_recover(runtime_file_user_dir()))
        puts("Character integrity: a cheat of the last session could not be settled; it stays until a later save");
}

int runtime_integrity_session_flags(void) {
    char title[16], dir[33];
    if (runtime_savedata_campaign(title, sizeof(title), dir, sizeof(dir)))
        return dcp_session_integrity_flags(runtime_file_user_dir(), title, dir);
    const char *installed = runtime_savedata_title();
    return installed ? dcp_session_integrity_flags(runtime_file_user_dir(), installed, NULL) : -1;
}

int runtime_integrity_character_flags(const char *character) {
    char title[16], dir[33];
    if (!character || !runtime_savedata_campaign(title, sizeof(title), dir, sizeof(dir))) return -1;
    return dcp_character_integrity(runtime_file_user_dir(), title, dir, character);
}
