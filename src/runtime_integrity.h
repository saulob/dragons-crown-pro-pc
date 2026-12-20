/* Character integrity in the game process (docs/ONLINE.md, Character integrity). */
#ifndef DCP_RUNTIME_INTEGRITY_H
#define DCP_RUNTIME_INTEGRITY_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The cheat-benefit sink (runtime_cheats_set_benefit_sink): marks, in the campaign save last mounted outside the Boss
 * Battle copy, only what gained (runtime_cheats.h), each scope once per save. Nothing is marked while isolated or before a
 * campaign save was mounted. It never reads or writes a file: the mark counts at once in every integrity this process reads
 * and a thread of its own writes it. runtime_integrity_cheat_used is the party form. */
void runtime_integrity_cheat_benefit(int benefit, uint64_t unit_or_owner);
void runtime_integrity_cheat_used(void);
/* runtime_savedata_set_campaign_written: the game wrote that campaign save, so its waiting cheats go to the characters that
 * changed, and the ones that could not be recorded are tried again. */
void runtime_integrity_campaign_written(const char *title, const char *dir);
/* Before the game runs: settles what the last session left waiting. */
void runtime_integrity_recover(void);
/* Another campaign began: what the one before it did not save is settled without it. */
void runtime_integrity_campaign_changed(void);
/* Does what the writer thread has to do next on the calling thread, after whatever another thread is writing. */
void runtime_integrity_flush(void);
/* Before the process ends: the same, with a last try of the marks that failed. */
void runtime_integrity_finish(void);
/* Cheats the store does not hold yet: while there is one, no waiting result may be published. */
int runtime_integrity_unwritten(void);
/* Called around a written campaign save: `before` its cheats are settled, and after. `after` is also called once the
 * cheats of a campaign that ended are settled, on the thread that settled them. */
void runtime_integrity_set_save_observers(void (*before)(void), void (*after)(void));

/* integrity_flags for the lobby hello: the mounted campaign save's, or every save of the title before one is mounted;
 * -1 when unknown. */
int runtime_integrity_session_flags(void);

enum { RUNTIME_INTEGRITY_ROSTER = 4, RUNTIME_INTEGRITY_ID = 33 };
/* Fills the character ids (32 hex) of the party's locally controlled human seats; returns how many. */
typedef int (*RuntimeIntegrityRoster)(char ids[RUNTIME_INTEGRITY_ROSTER][RUNTIME_INTEGRITY_ID]);
void runtime_integrity_set_roster(RuntimeIntegrityRoster roster);
/* 1 with the id of the character a unit (or owner) belongs to when a human seat this PC controls plays it, 0 for any other
 * unit (an AI ally, an enemy), -1 when that cannot be told. */
typedef int (*RuntimeIntegrityUnitCharacter)(uint64_t unit_or_owner, char id[RUNTIME_INTEGRITY_ID]);
void runtime_integrity_set_unit_character(RuntimeIntegrityUnitCharacter character);
/* The same for a character's record in the game's memory. */
void runtime_integrity_set_record_character(RuntimeIntegrityUnitCharacter character);
/* One character of the mounted campaign save: 0 clean, its cheat and Editor bits, or -1 when unknown. */
int runtime_integrity_character_flags(const char *character);

#ifdef __cplusplus
}
#endif

#endif
