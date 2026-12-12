// The Controller Assignment rows of the launcher's Controls page (desktop): which player each connected controller model
// plays. Saved as controller_assignments (src/dcp_pad_assign.h); the game applies it at the next start.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace trg {
class SettingsStore;
class Ui;
}

namespace dcp {

struct DetectedController {
    uint64_t key = 0; // dcp_pad_assign_key_from_guid: the same for every controller of one model
    std::string name;
    unsigned vendor = 0;
    unsigned product = 0;
    int count = 1;
};

// One entry per model, in detection order, with how many controllers of it are connected.
std::vector<DetectedController> GroupControllers(const std::vector<DetectedController>& found);

// The saved list with `key` set to `request` (src/dcp_pad_assign.h); false, and nothing changed, when the list is full.
bool ApplyAssignment(trg::SettingsStore& settings, uint64_t key, int request);

// Drops the saved assignments of the models that are not in `detected`; returns how many.
size_t ForgetAbsentAssignments(trg::SettingsStore& settings, const std::vector<DetectedController>& detected);

// Where a row's combo was drawn, in screen pixels, for the tests.
struct AssignmentControl {
    uint64_t key = 0;
    float left = 0, top = 0, right = 0, bottom = 0;
};

void DrawControllerAssignments(trg::Ui& ui, const std::vector<DetectedController>& detected,
                               std::vector<AssignmentControl>* controls = nullptr);

} // namespace dcp
