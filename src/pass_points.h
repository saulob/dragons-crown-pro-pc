/* Points the game converts between passes (a health bar over its owner, a name, a prompt, the pointer over the world).
 * It converts them with its own pass bank, while the frame commit draws moved, scaled and taller copies; a conversion
 * between the world and the screen then misses what is drawn. The hook converts those through what is drawn. World to
 * world and the fairy pointer's pass 0x28 stay the game's, because picking and the messages to other machines use them. */
#ifndef DCP_PASS_POINTS_H
#define DCP_PASS_POINTS_H

#include <stddef.h>
#include <stdint.h>

#include "advanced_camera.h"
#include "guest_hook.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const uint8_t *passes; /* the main view's pass bank */
    AdvancedCameraTransform transform;
    float growth; /* the target's height over 16:9's; 1 or less: 16:9 or wider */
    int framed;   /* only the centred 16:9 is shown */
    uint64_t parallax_known;
    float parallax[ADVANCED_CAMERA_PASSES][2];
} PassPointsFrame;

/* Pass `src`'s point in pass `dst` as drawn; 0 when the game's own conversion already holds. */
int pass_points_convert(const PassPointsFrame *frame, uint32_t dst, uint32_t src, const float in[2], float out[2]);

/* At each frame commit; NULL goes back to the game's conversions. */
void pass_points_publish(const PassPointsFrame *frame);

/* The conversion function, called just before the pointer's draw site; 0 when it is not the known one. */
uint32_t pass_points_locate(const uint8_t *image, uint64_t size, uint32_t pointer_site);
size_t pass_points_stub_bytes(void);
int pass_points_install(uint8_t *image, uint64_t size, uint64_t entry, uint32_t function, uint8_t *stubs, size_t stubs_size);

/* rdi = out, esi = destination pass, edx = source pass, rcx = the point; returns rdi. */
void GUEST_HOOK_ABI pass_points_hook(GuestRegs *regs);

#ifdef __cplusplus
}
#endif

#endif
