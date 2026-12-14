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
int dcp_character_integrity(const char *user_dir, const char *title_id, const char *save_dir, const char *character);
int dcp_character_integrity_settle(const char *user_dir, const char *title_id, const char *save_dir);

#define CHEAT_USED 1u
#define UNRESOLVED 8u /* character_integrity.h kIntegrityUnresolved */
#define MARK_ATTEMPTS 3
#define SHARED_SCOPE "shared"
#define MARKED_MAX 16

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static atomic_uint settled;
static unsigned failed_generation, failures;
static _Atomic(RuntimeIntegrityRoster) roster_source;
static _Atomic(RuntimeIntegrityUnitCharacter) unit_source;
/* The scopes and bits already marked for the current save generation, so each is written once. */
static unsigned marked_generation;
static struct {
    char scope[RUNTIME_INTEGRITY_ID];
    unsigned bits;
} marked[MARKED_MAX];
static int marked_count;

void runtime_integrity_set_roster(RuntimeIntegrityRoster roster) {
    atomic_store(&roster_source, roster);
}

void runtime_integrity_set_unit_character(RuntimeIntegrityUnitCharacter character) {
    atomic_store(&unit_source, character);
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

static void mark_scopes(const char *title, const char *dir, unsigned generation, char scopes[][RUNTIME_INTEGRITY_ID], int count,
                        unsigned bits) {
    if (marked_generation != generation) marked_generation = generation, marked_count = 0;
    const char *fresh[RUNTIME_INTEGRITY_ROSTER + 1];
    int new_count = 0;
    for (int i = 0; i < count && new_count < RUNTIME_INTEGRITY_ROSTER + 1; ++i)
        if (!already_marked(scopes[i], bits)) fresh[new_count++] = scopes[i];
    if (!new_count) return;
    if (!dcp_character_integrity_mark(runtime_file_user_dir(), title, dir, fresh, new_count, bits)) {
        note_failure(title, dir, generation);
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
    if (benefit == CHEAT_BENEFIT_UNIT) {
        const RuntimeIntegrityUnitCharacter character = atomic_load(&unit_source);
        return character ? character(unit, scopes[0]) : -1;
    }
    const RuntimeIntegrityRoster roster = atomic_load(&roster_source);
    const int count = roster ? roster(scopes) : 0;
    return count > 0 ? count : -1;
}

void runtime_integrity_cheat_benefit(int benefit, uint64_t unit) {
    const unsigned marker = runtime_savedata_campaign_marker();
    if (!marker || atomic_load_explicit(&settled, memory_order_acquire) == marker) return;
    if (pthread_mutex_trylock(&lock)) return;
    char title[16], dir[33];
    const unsigned generation = runtime_savedata_campaign(title, sizeof(title), dir, sizeof(dir));
    if (generation == marker && runtime_savedata_campaign_marker() == generation && atomic_load(&settled) != generation) {
        char scopes[RUNTIME_INTEGRITY_ROSTER][RUNTIME_INTEGRITY_ID];
        const int count = benefit_scopes(benefit, unit, scopes);
        if (count > 0) {
            mark_scopes(title, dir, generation, scopes, count, CHEAT_USED);
        } else if (count < 0) {
            char shared[1][RUNTIME_INTEGRITY_ID] = {SHARED_SCOPE};
            mark_scopes(title, dir, generation, shared, 1, CHEAT_USED | UNRESOLVED);
        }
    }
    pthread_mutex_unlock(&lock);
}

void runtime_integrity_cheat_used(void) {
    runtime_integrity_cheat_benefit(CHEAT_BENEFIT_PARTY, 0);
}

void runtime_integrity_campaign_written(const char *title, const char *dir) {
    if (title && dir && !dcp_character_integrity_settle(runtime_file_user_dir(), title, dir))
        printf("Character integrity: an unattributed cheat in %s/%s stays save-wide until a later save\n", title, dir);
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
