/* DEBUG_SAULO DCP-YE8YUH: temporary trace of a boot that never reaches the title. */
#ifndef DCP_STARTUP_DIAG_H
#define DCP_STARTUP_DIAG_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Logs the resources and archive entries the boot asks for, and reports where the guest threads wait when the window
 * closes. `image` is the loaded guest image. */
void startup_diag_start(const char *app0, const void *image, uint64_t size);

#ifdef __cplusplus
}
#endif

#endif
