#include "boss_battle_telemetry.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

static BossBattleTelemetrySink sink;
static BossBattleTelemetryProbes probes;
static int (*online_source)(BossBattleTelemetryOnline *out);
static atomic_int cheat_used;
static atomic_int stage_cheat_used;

/* Game thread only. */
static struct {
    BossBattleTelemetryAttempt attempt;
    int open;
    uint32_t started_ms;
    int session_integrity;
} now = {.session_integrity = -1};

static struct {
    BossBattleTelemetryRun run;
    int active, context_known;
} run;

static struct {
    int open, round, save_integrity;
    unsigned attempt_flags;
} stage;

void boss_battle_telemetry_set_sink(const BossBattleTelemetrySink *next) {
    if (next) sink = *next;
    else memset(&sink, 0, sizeof(sink));
}

int boss_battle_telemetry_enabled(void) {
    return sink.finished && sink.new_id;
}

void boss_battle_telemetry_set_probes(const BossBattleTelemetryProbes *next) {
    if (next) probes = *next;
    else memset(&probes, 0, sizeof(probes));
}

void boss_battle_telemetry_set_online_source(int (*source)(BossBattleTelemetryOnline *out)) {
    online_source = source;
}

void boss_battle_telemetry_reset(void) {
    memset(&now, 0, sizeof(now));
    now.session_integrity = -1;
    memset(&run, 0, sizeof(run));
    memset(&stage, 0, sizeof(stage));
    atomic_store(&cheat_used, 0);
    atomic_store(&stage_cheat_used, 0);
}

static const char *const kReasons[] = {"save_cheats", "save_editor", "integrity_unknown", "cheat_active", "cheat_used",
                                        "timing_unknown"};

const char *boss_battle_telemetry_reason_name(unsigned bit) {
    for (unsigned i = 0; i < sizeof(kReasons) / sizeof(kReasons[0]); ++i)
        if (bit == 1u << i) return kReasons[i];
    return NULL;
}

unsigned boss_battle_telemetry_ineligible(int save_integrity, unsigned attempt_flags, int won, int timing_known) {
    unsigned reasons = 0;
    if (save_integrity < 0 || save_integrity > 3) reasons |= BOSS_BATTLE_INELIGIBLE_INTEGRITY_UNKNOWN;
    else {
        if (save_integrity & 1) reasons |= BOSS_BATTLE_INELIGIBLE_SAVE_CHEATS;
        if (save_integrity & 2) reasons |= BOSS_BATTLE_INELIGIBLE_SAVE_EDITOR;
    }
    if (attempt_flags & BOSS_BATTLE_ATTEMPT_CHEAT_ACTIVE) reasons |= BOSS_BATTLE_INELIGIBLE_CHEAT_ACTIVE;
    if (attempt_flags & BOSS_BATTLE_ATTEMPT_CHEAT_USED) reasons |= BOSS_BATTLE_INELIGIBLE_CHEAT_USED;
    if (won && !timing_known) reasons |= BOSS_BATTLE_INELIGIBLE_TIMING_UNKNOWN;
    return reasons;
}

static void reasons_text(unsigned reasons, char *out, size_t size) {
    size_t used = 0;
    out[0] = 0;
    for (unsigned i = 0; i < sizeof(kReasons) / sizeof(kReasons[0]) && used < size; ++i)
        if (reasons & (1u << i)) used += (size_t)snprintf(out + used, size - used, "%s%s", used ? "," : "", kReasons[i]);
}

static int integrity_now(void) {
    return probes.save_integrity ? probes.save_integrity() : -1;
}

void boss_battle_telemetry_session_begin(void) {
    atomic_store(&cheat_used, 0);
    now.session_integrity = integrity_now();
}

void boss_battle_telemetry_cheat_used(void) {
    atomic_store(&cheat_used, 1);
    atomic_store(&stage_cheat_used, 1);
}

static int cheats_active(void) {
    return probes.cheats_active && probes.cheats_active();
}

static void classify(BossBattleTelemetryAttempt *a, const BossBattleTelemetryStart *start) {
    BossBattleTelemetryOnline online = {0};
    if (online_source && online_source(&online) && online.online && online.members > 1) {
        a->mode = BOSS_BATTLE_TELEMETRY_MODE_ONLINE_COOP;
        a->humans = online.members;
        a->npcs = start->party_slots >= online.members ? start->party_slots - online.members : -1;
        a->role = online.role;
        snprintf(a->encounter, sizeof(a->encounter), "%s", online.encounter);
        return;
    }
    a->role = BOSS_BATTLE_TELEMETRY_ROLE_NONE;
    if (start->remote_slots > 0) {
        a->mode = BOSS_BATTLE_TELEMETRY_MODE_UNKNOWN;
        a->humans = a->npcs = -1;
        return;
    }
    if (start->party_slots <= 1) {
        a->mode = BOSS_BATTLE_TELEMETRY_MODE_SOLO;
        a->humans = 1;
        a->npcs = 0;
        return;
    }
    if (!probes.seat_human) {
        a->mode = BOSS_BATTLE_TELEMETRY_MODE_UNKNOWN;
        a->humans = a->npcs = -1;
        return;
    }
    int humans = 0;
    for (int i = 0; i < start->local_count && i < 4; ++i) {
        const int human = probes.seat_human(start->local_slots[i]);
        if (human < 0) {
            a->mode = BOSS_BATTLE_TELEMETRY_MODE_UNKNOWN;
            a->humans = a->npcs = -1;
            return;
        }
        humans += human != 0;
    }
    if (humans < 1) humans = 1;
    a->humans = humans;
    a->npcs = start->party_slots - humans;
    a->mode = humans > 1 ? BOSS_BATTLE_TELEMETRY_MODE_LOCAL_COOP : BOSS_BATTLE_TELEMETRY_MODE_SOLO_NPC;
}

static const char *mode_text(BossBattleTelemetryMode mode) {
    static const char *const names[] = {"unknown", "solo", "solo with NPCs", "local co-op", "online co-op"};
    return names[mode];
}

void boss_battle_telemetry_attempt_begin(const BossBattleTelemetryStart *start) {
    if (!boss_battle_telemetry_enabled() || !start || !start->boss) return;
    /* The party may not have been seated when the session began. */
    if (now.session_integrity < 0) now.session_integrity = integrity_now();
    BossBattleTelemetryAttempt *a = &now.attempt;
    memset(a, 0, sizeof(*a));
    sink.new_id(a->attempt);
    sink.new_id(a->id);
    a->boss = start->boss;
    a->class_index = start->class_index;
    a->level = start->level;
    a->difficulty = start->difficulty;
    a->run_position = -1;
    classify(a, start);
    if (a->role == BOSS_BATTLE_TELEMETRY_ROLE_GUEST) a->difficulty = -1;
    if (start->fight_all && run.active) {
        snprintf(a->run, sizeof(a->run), "%s", run.run.run);
        a->run_position = start->run_position;
        if (!run.context_known) {
            run.context_known = 1;
            run.run.class_index = a->class_index;
            run.run.level = a->level;
            run.run.difficulty = a->difficulty;
            run.run.mode = a->mode;
            run.run.humans = a->humans;
            run.run.role = a->role;
            run.run.save_integrity = now.session_integrity;
        }
    }
    a->save_integrity = now.session_integrity;
    a->outcome = BOSS_BATTLE_TELEMETRY_UNKNOWN;
    if (cheats_active()) a->attempt_flags |= BOSS_BATTLE_ATTEMPT_CHEAT_ACTIVE;
    now.open = 1;
    now.started_ms = start->host_ms;
    printf("Boss Battle Telemetry: attempt started id=%.8s boss=%s mode=%s%s\n", a->attempt, a->boss, mode_text(a->mode),
           a->run[0] ? " (Fight All)" : "");
    if (sink.started) sink.started(a);
}

void boss_battle_telemetry_tick(void) {
    if (now.open && cheats_active()) now.attempt.attempt_flags |= BOSS_BATTLE_ATTEMPT_CHEAT_ACTIVE;
}

static void close_attempt(BossBattleTelemetryOutcome outcome, uint32_t ticks, uint32_t ms, uint32_t wall_ms, int timing_known) {
    BossBattleTelemetryAttempt *a = &now.attempt;
    now.open = 0;
    a->outcome = outcome;
    a->fight_ticks = ticks;
    a->fight_ms = ms;
    a->wall_ms = wall_ms;
    a->timing_known = timing_known;
    if (atomic_load(&cheat_used)) a->attempt_flags |= BOSS_BATTLE_ATTEMPT_CHEAT_USED;
    if (a->save_integrity < 0) a->save_integrity = integrity_now();
    a->ineligible = boss_battle_telemetry_ineligible(a->save_integrity, a->attempt_flags, outcome == BOSS_BATTLE_TELEMETRY_WIN,
                                                     timing_known);
    if (a->run[0]) {
        run.run.attempt_flags |= a->attempt_flags;
        run.run.ineligible |= a->ineligible & ~BOSS_BATTLE_INELIGIBLE_TIMING_UNKNOWN;
    }
    printf("Boss Battle Telemetry: result queued id=%.8s outcome=%d\n", a->attempt, (int)outcome);
    if (a->ineligible) {
        char reasons[128];
        reasons_text(a->ineligible, reasons, sizeof(reasons));
        printf("Boss Battle Telemetry: result ineligible id=%.8s reason=%s\n", a->attempt, reasons);
    }
    sink.finished(a);
}

void boss_battle_telemetry_attempt_end(BossBattleTelemetryOutcome outcome, uint32_t fight_ticks, uint32_t fight_ms, uint32_t host_ms) {
    if (!now.open) return;
    close_attempt(outcome, fight_ticks, fight_ms, host_ms - now.started_ms, 1);
}

void boss_battle_telemetry_attempt_abandon(void) {
    if (!now.open) return;
    close_attempt(BOSS_BATTLE_TELEMETRY_INTERRUPTED, 0, 0, 0, 0);
}

enum { STAGE_END_ACT = 5, TOWN_ROUND = 9, END_KIND_GAME_OVER = 3 };

/* The stage-end kinds the game counts as a clear for its own records (the same mask Boss Battle reads). */
static int stage_clear_kind(int kind) {
    return kind >= 0 && kind <= 11 && (0xf07 >> kind & 1);
}

void boss_battle_telemetry_scene(int act, int round, int end_kind) {
    if (!sink.stage_finished || !sink.new_id) return;
    if (round < 0 || round == TOWN_ROUND) {
        stage.open = 0;
        return;
    }
    if (act != STAGE_END_ACT) {
        if (!stage.open) {
            stage.open = 1;
            stage.round = round;
            stage.save_integrity = integrity_now();
            stage.attempt_flags = 0;
            atomic_store(&stage_cheat_used, 0);
        }
        if (cheats_active()) stage.attempt_flags |= BOSS_BATTLE_ATTEMPT_CHEAT_ACTIVE;
        return;
    }
    if (!stage.open) return;
    stage.open = 0;
    BossBattleTelemetryStage s;
    memset(&s, 0, sizeof(s));
    sink.new_id(s.id);
    s.round = round;
    s.outcome = stage_clear_kind(end_kind)            ? BOSS_BATTLE_STAGE_CLEAR
                : end_kind == END_KIND_GAME_OVER      ? BOSS_BATTLE_STAGE_FAIL
                                                      : BOSS_BATTLE_STAGE_LEFT;
    s.class_index = -1;
    if (!probes.local_player || !probes.local_player(&s.class_index, &s.level)) s.class_index = -1, s.level = 0;
    BossBattleTelemetryOnline online = {0};
    s.mode = online_source && online_source(&online) && online.online && online.members > 1 ? BOSS_BATTLE_TELEMETRY_MODE_ONLINE_COOP
                                                                                          : BOSS_BATTLE_TELEMETRY_MODE_UNKNOWN;
    /* The party may not have been seated on the stage's first frame. */
    s.save_integrity = stage.save_integrity < 0 ? integrity_now() : stage.save_integrity;
    s.attempt_flags = stage.attempt_flags;
    if (atomic_exchange(&stage_cheat_used, 0)) s.attempt_flags |= BOSS_BATTLE_ATTEMPT_CHEAT_USED;
    s.ineligible = boss_battle_telemetry_ineligible(s.save_integrity, s.attempt_flags, 0, 1);
    char reasons[128];
    reasons_text(s.ineligible, reasons, sizeof(reasons));
    printf("Boss Battle Telemetry: stage ended id=%.8s round=%d outcome=%d end kind=%d%s%s%s\n", s.id, round, (int)s.outcome,
           end_kind, s.ineligible ? " (not ranked: " : "", reasons, s.ineligible ? ")" : "");
    sink.stage_finished(&s);
}

void boss_battle_telemetry_run_begin(void) {
    if (!boss_battle_telemetry_enabled()) return;
    memset(&run, 0, sizeof(run));
    sink.new_id(run.run.run);
    run.run.class_index = run.run.difficulty = run.run.humans = run.run.save_integrity = -1;
    run.active = 1;
}

void boss_battle_telemetry_run_end(BossBattleTelemetryRunOutcome outcome, int cleared, uint32_t combat_ms) {
    if (!run.active || !boss_battle_telemetry_enabled()) return;
    run.active = 0;
    BossBattleTelemetryRun *r = &run.run;
    sink.new_id(r->id);
    r->outcome = outcome;
    r->cleared = cleared;
    r->combat_ms = combat_ms;
    r->ineligible |= boss_battle_telemetry_ineligible(r->save_integrity, r->attempt_flags, 0, 1);
    printf("Boss Battle Telemetry: Fight All result queued id=%.8s outcome=%d cleared=%d\n", r->run, (int)outcome, cleared);
    if (sink.run_finished) sink.run_finished(r);
}

void boss_battle_telemetry_run_abort(void) {
    if (run.active) boss_battle_telemetry_run_end(BOSS_BATTLE_TELEMETRY_RUN_UNKNOWN, -1, 0);
}
