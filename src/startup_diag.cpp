// DEBUG_SAULO DCP-YE8YUH: temporary trace of a windowed boot that never reaches the title. Remove with the fix.
#include "startup_diag.h"

#include "headless_boot.h"
#include "startup_phase.h"

namespace {
void Report() {
    boot_trace_report("window closed");
}
} // namespace

extern "C" void startup_diag_start(const char* app0, const void* image, uint64_t size) {
    boot_trace_start("DEBUG_SAULO startup", app0, image, size);
    dcp_startup_set_exit_report(Report);
}
