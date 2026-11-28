#ifndef DCP_TROPHY_RUNTIME_H
#define DCP_TROPHY_RUNTIME_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void trophy_runtime_configure(const char *app0, const char *user_dir);

int32_t trophy_runtime_create_context(int32_t *context, int32_t user, uint32_t label, uint64_t options);
int32_t trophy_runtime_create_handle(int32_t *handle);
int32_t trophy_runtime_register_context(int32_t context, int32_t handle, uint64_t options);
int32_t trophy_runtime_destroy_handle(int32_t handle);
int32_t trophy_runtime_destroy_context(int32_t context);
int32_t trophy_runtime_unlock(int32_t context, int32_t handle, int32_t trophy_id, int32_t *platinum_id);
int32_t trophy_runtime_game_info(int32_t context, int32_t handle, void *details, void *data);
int32_t trophy_runtime_trophy_info(int32_t context, int32_t handle, int32_t trophy_id, void *details, void *data);
int32_t trophy_runtime_unlock_state(int32_t context, int32_t handle, uint32_t *flags, uint32_t *count);

/* A trophy just earned, for the in-game notification. grade is the Grade value (0: unknown, the list is unreadable, and
 * name is empty); icon is a UTF-8 path, empty when there is none. */
typedef struct {
    int32_t id;
    int32_t grade;
    char name[256];
    char np_comm_id[16];
    char icon[1024];
} TrophyRuntimeNotice;

/* Takes the oldest notice in unlock order; 0 when there is none. */
int trophy_runtime_take_notice(TrophyRuntimeNotice *out);
/* The game's icon from its trophy pack (UTF-8 path) for test notifications; 0 when unknown or too long for `size`. */
int trophy_runtime_game_icon(char *out, int size);

/* Each trophy the game earns from now on (grade as in TrophyRuntimeNotice), for the Leaderboards; null stops it. */
void trophy_runtime_set_unlock_listener(void (*listener)(const char *np_comm_id, int32_t id, int32_t grade));
/* The configured set: its NP Communication ID and trophy count (0 when the list is unreadable); 0 without a set. */
int trophy_runtime_set_info(char *np_comm_id, int size, int32_t *trophies);

#ifdef __cplusplus
}
#endif

#endif
