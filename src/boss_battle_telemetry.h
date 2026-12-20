/* Boss Battle results as structured events for Share Boss Battle Statistics (docs/ONLINE.md). boss_battle.c reports the
 * points where its own records are decided; this module adds the attempt's identity, context and integrity and hands
 * each event to the sink (the sender, boss_battle_telemetry_sender.cpp). Nothing here blocks: the sink only queues. */
#ifndef DCP_BOSS_BATTLE_TELEMETRY_H
#define DCP_BOSS_BATTLE_TELEMETRY_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { BOSS_BATTLE_TELEMETRY_FORMAT = 1, BOSS_BATTLE_TELEMETRY_TIMING = 1, BOSS_BATTLE_TELEMETRY_ID = 33 };

typedef enum {
    BOSS_BATTLE_TELEMETRY_MODE_UNKNOWN,
    BOSS_BATTLE_TELEMETRY_MODE_SOLO,
    BOSS_BATTLE_TELEMETRY_MODE_SOLO_NPC,
    BOSS_BATTLE_TELEMETRY_MODE_LOCAL_COOP,
    BOSS_BATTLE_TELEMETRY_MODE_ONLINE_COOP
} BossBattleTelemetryMode;

typedef enum { BOSS_BATTLE_TELEMETRY_ROLE_NONE, BOSS_BATTLE_TELEMETRY_ROLE_HOST, BOSS_BATTLE_TELEMETRY_ROLE_GUEST } BossBattleTelemetryRole;

typedef enum {
    BOSS_BATTLE_TELEMETRY_WIN,
    BOSS_BATTLE_TELEMETRY_DEATH,
    BOSS_BATTLE_TELEMETRY_QUIT,
    BOSS_BATTLE_TELEMETRY_INTERRUPTED, /* the session ended with the fight still open (title, crash found at the next start) */
    BOSS_BATTLE_TELEMETRY_UNKNOWN      /* the arena was left without an outcome the game decided */
} BossBattleTelemetryOutcome;

/* A run's end: clear, death or quit as the run's own record says; interrupted or unknown otherwise. */
typedef enum {
    BOSS_BATTLE_TELEMETRY_RUN_CLEAR,
    BOSS_BATTLE_TELEMETRY_RUN_DEATH,
    BOSS_BATTLE_TELEMETRY_RUN_QUIT,
    BOSS_BATTLE_TELEMETRY_RUN_INTERRUPTED,
    BOSS_BATTLE_TELEMETRY_RUN_UNKNOWN
} BossBattleTelemetryRunOutcome;

/* What made an attempt ineligible for a ranking; a set bit never clears for that attempt. */
enum {
    BOSS_BATTLE_INELIGIBLE_SAVE_CHEATS = 1 << 0,
    BOSS_BATTLE_INELIGIBLE_SAVE_EDITOR = 1 << 1,
    BOSS_BATTLE_INELIGIBLE_INTEGRITY_UNKNOWN = 1 << 2,
    BOSS_BATTLE_INELIGIBLE_CHEAT_ACTIVE = 1 << 3,
    BOSS_BATTLE_INELIGIBLE_CHEAT_USED = 1 << 4,
    BOSS_BATTLE_INELIGIBLE_TIMING_UNKNOWN = 1 << 5
};
/* attempt_flags on the wire: what happened during the attempt itself. */
enum { BOSS_BATTLE_ATTEMPT_CHEAT_ACTIVE = 1 << 0, BOSS_BATTLE_ATTEMPT_CHEAT_USED = 1 << 1 };

typedef struct {
    char id[BOSS_BATTLE_TELEMETRY_ID];      /* this event */
    char attempt[BOSS_BATTLE_TELEMETRY_ID]; /* the attempt; the same id in its started and result events */
    char run[BOSS_BATTLE_TELEMETRY_ID];     /* the Fight All run, "" outside one */
    int run_position;                       /* bosses the run had won before this one; -1 outside a run */
    const char *boss;                       /* stable id, never translated */
    int class_index;                        /* 0 Fighter .. 5 Wizard, -1 unknown */
    int level;                              /* at the attempt's start, 0 unknown */
    int difficulty;                         /* the game's raw byte, -1 unknown (online guests: the host decides) */
    BossBattleTelemetryMode mode;
    int humans, npcs; /* -1 unknown */
    BossBattleTelemetryRole role;
    char encounter[25]; /* online: room id + host start number, the same for every player of the fight; "" otherwise */
    int save_integrity; /* the campaign save's integrity_flags: 0..3, -1 unknown */
    unsigned attempt_flags;
    unsigned ineligible;
    BossBattleTelemetryOutcome outcome;
    uint32_t fight_ticks, fight_ms, wall_ms; /* from Playable to the outcome */
    int timing_known;
} BossBattleTelemetryAttempt;

typedef struct {
    char id[BOSS_BATTLE_TELEMETRY_ID];
    char run[BOSS_BATTLE_TELEMETRY_ID];
    BossBattleTelemetryRunOutcome outcome;
    int cleared;
    uint32_t combat_ms;
    int class_index, level, difficulty;
    BossBattleTelemetryMode mode;
    int humans;
    BossBattleTelemetryRole role;
    int save_integrity;
    unsigned attempt_flags, ineligible; /* the union over the run's attempts */
} BossBattleTelemetryRun;

/* A campaign stage ended through the game's own stage-end act (outside Boss Battle): its kind says clear, game over or
 * left. For the Leaderboards' Players boards; never a statistic. */
typedef enum { BOSS_BATTLE_STAGE_CLEAR, BOSS_BATTLE_STAGE_FAIL, BOSS_BATTLE_STAGE_LEFT } BossBattleStageOutcome;

typedef struct {
    char id[BOSS_BATTLE_TELEMETRY_ID];
    int round;
    BossBattleStageOutcome outcome;
    int class_index, level; /* the local player's at the stage end; -1 / 0 unknown */
    BossBattleTelemetryMode mode;
    int save_integrity;
    unsigned attempt_flags, ineligible;
} BossBattleTelemetryStage;

/* Where the events go. `started` lets the sender remember an open attempt so a crash still reports it later. Unset (or
 * sharing off): nothing is built. */
typedef struct {
    void (*started)(const BossBattleTelemetryAttempt *attempt);
    void (*finished)(const BossBattleTelemetryAttempt *attempt);
    void (*run_finished)(const BossBattleTelemetryRun *run);
    void (*new_id)(char out[BOSS_BATTLE_TELEMETRY_ID]);
    void (*stage_finished)(const BossBattleTelemetryStage *stage);
} BossBattleTelemetrySink;
void boss_battle_telemetry_set_sink(const BossBattleTelemetrySink *sink);
int boss_battle_telemetry_enabled(void);

/* The game's side, set by the loader: any gameplay cheat or multiplier on now; the campaign save's integrity_flags
 * (-1 unknown); whether a locally owned party seat is a player's (1) or an NPC's (0), -1 when that cannot be told. */
typedef struct {
    int (*cheats_active)(void);
    int (*save_integrity)(void);
    int (*seat_human)(int slot);
    /* The local player's class and level from its unit's tick; 0 when no unit was seen lately. */
    int (*local_player)(int *class_index, int *level);
} BossBattleTelemetryProbes;
void boss_battle_telemetry_set_probes(const BossBattleTelemetryProbes *probes);

/* Boss Battle Online's view of the fight, set by the hooks: role, players, the encounter key. */
typedef struct BossBattleTelemetryOnline {
    int online; /* a Boss Battle room with other players */
    BossBattleTelemetryRole role;
    int members;
    char encounter[25];
} BossBattleTelemetryOnline;
void boss_battle_telemetry_set_online_source(int (*source)(BossBattleTelemetryOnline *out));

/* A session was opened in the Inn: the campaign save's integrity is read here, before the copy is mounted. */
void boss_battle_telemetry_session_begin(void);

typedef struct {
    const char *boss;
    int class_index, level, difficulty;
    int party_slots;          /* occupied party seats */
    int local_slots[4];       /* seat index of each locally owned seat */
    int local_count;
    int remote_slots;         /* seats owned by other machines */
    int fight_all, run_position;
    uint32_t host_ms;
} BossBattleTelemetryStart;
/* The fight became playable: an Attempt was recorded. */
void boss_battle_telemetry_attempt_begin(const BossBattleTelemetryStart *start);
/* Once per fight tick. */
void boss_battle_telemetry_tick(void);
/* From the cheat-use sink, any thread. */
void boss_battle_telemetry_cheat_used(void);
/* The outcome boss_battle.c recorded (or none); `host_ms` closes the wall-clock span. */
void boss_battle_telemetry_attempt_end(BossBattleTelemetryOutcome outcome, uint32_t fight_ticks, uint32_t fight_ms, uint32_t host_ms);
/* The session ended while an attempt was still open. */
void boss_battle_telemetry_attempt_abandon(void);

/* Every scene frame outside a Boss Battle session: a stage opens on its first frame away from town and closes at its
 * stage-end act, whose `end_kind` decides the outcome. Leaving without that act (title, crash) reports nothing. */
void boss_battle_telemetry_scene(int act, int round, int end_kind);
void combat_statistics_service_start(const char *settings_file, const char *user_dir, int online_play);
/* Before the process ends: what no thread has written yet, the cheats first (runtime_set_exit_step). */
void combat_statistics_service_exit(void);
void combat_statistics_cheat_used(void);
int combat_statistics_party_integrity(void);
/* A character integrity mark was written: the next combat_statistics_party_integrity reads the file again. */
void combat_statistics_integrity_changed(void);
/* The host's cumulative combat totals for this client's seats, from a private room attribute. Validated and applied on
 * the next scene frame; 0 when the sender is not the host or the payload is not one. */
void combat_remote_internal_update(uint16_t from, const uint8_t *data, size_t size);

void boss_battle_telemetry_run_begin(void);
void boss_battle_telemetry_run_end(BossBattleTelemetryRunOutcome outcome, int cleared, uint32_t combat_ms);
/* A run stopped for a technical reason: its end is unknown. */
void boss_battle_telemetry_run_abort(void);

/* Share Boss Battle Statistics (`share`) and the Leaderboards (`publish`: Online Play on and the Leaderboards notice
 * confirmed), boss_battle_telemetry_service.cpp. Both off: results waiting for delivery are discarded and nothing is
 * built; otherwise results go to the lobby in the background with the player's online identity. */
void boss_battle_telemetry_service_start(const char *settings_file, const char *user_dir, int share, int publish);
/* Engine ticks drawn per displayed frame: 1 normally, 2 or more with Native High Refresh Rate. Results carry it so the
 * lobby ranks only fight times measured in a verified frame mode. */
void boss_battle_telemetry_set_frames_per_tick(int frames);

/* For the tests: what the eligibility rules make of these facts. */
unsigned boss_battle_telemetry_ineligible(int save_integrity, unsigned attempt_flags, int won, int timing_known);
const char *boss_battle_telemetry_reason_name(unsigned bit);
void boss_battle_telemetry_reset(void);

#ifdef __cplusplus
}
#endif

#endif
