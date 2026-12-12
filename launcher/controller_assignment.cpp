#include "controller_assignment.h"

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <string>
#include <vector>

#include <imgui.h>

#include "dcp_pad_assign.h"
#include "localization/ui_text.h"
#include "settings.h"
#include "trg/launcher.h"
#include "trg/layout.h"
#include "trg/settings.h"

namespace dcp {
namespace {

constexpr char kHelp[] =
    "Chooses the player each connected controller plays. Auto keeps the automatic order. Controllers that Steam Input, "
    "DS4Windows or ViGEm add are listed like any other; set one to Disabled to leave it out. An assignment covers every "
    "controller of the same model, is kept while the controller is unplugged and applies at the next game start. A "
    "controller assigned to a player gets it even where Keyboard Player keeps it; the keyboard then shares that player.";
constexpr char kConflictHelp[] =
    "Two controllers ask for the same player: the first one detected gets it, and the other takes a free player.";
constexpr char kIdenticalHelp[] = "identical controllers: Disabled covers all of them, a player goes to the first detected.";
constexpr char kAbsentHelp[] = "saved for controllers that are not connected.";

constexpr int kRequests[] = {DCP_PAD_REQUEST_AUTO, 1, 2, 3, 4, DCP_PAD_REQUEST_DISABLED};

DcpPadRequests Saved(const trg::SettingsStore& settings) {
    DcpPadRequests saved;
    dcp_pad_assign_parse(settings.Get(kControllerAssignmentsKey, "").c_str(), &saved);
    return saved;
}

void Store(trg::SettingsStore& settings, const DcpPadRequests& requests) {
    char text[DCP_PAD_ASSIGN_MAX * 32];
    dcp_pad_assign_format(&requests, text, sizeof(text));
    settings.Set(kControllerAssignmentsKey, text);
}

std::string ModelText(const DetectedController& controller) {
    char ids[16];
    std::snprintf(ids, sizeof(ids), "%04x:%04x", controller.vendor & 0xffffu, controller.product & 0xffffu);
    std::string text = ids;
    if (controller.count > 1) {
        text += "  x" + std::to_string(controller.count) + "  " + Tr(kIdenticalHelp);
    }
    return text;
}

// Device names come from the driver and can be long; a label never widens the row.
std::string FitLabel(const trg::Ui& ui, std::string text) {
    const float row_width = ImGui::GetContentRegionAvail().x;
    const float room = row_width - trg::layout::ControlColumnWidth(row_width, ui.scale()) -
                       2.0f * ImGui::GetStyle().CellPadding.x - 16.0f * ui.scale();
    ImGui::PushFont(ui.fonts().semibold, trg::layout::kTextLabel);
    const auto fits = [&](const std::string& candidate) { return ImGui::CalcTextSize(candidate.c_str()).x <= room; };
    if (!fits(text)) {
        while (!text.empty()) {
            do {
                text.pop_back();
            } while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xc0u) == 0x80u);
            if (fits(text + "...")) {
                break;
            }
        }
        text += "...";
    }
    ImGui::PopFont();
    return text;
}

} // namespace

std::vector<DetectedController> GroupControllers(const std::vector<DetectedController>& found) {
    std::vector<DetectedController> grouped;
    for (const DetectedController& controller : found) {
        const auto same = std::find_if(grouped.begin(), grouped.end(),
                                       [&](const DetectedController& other) { return other.key == controller.key; });
        if (same == grouped.end()) {
            grouped.push_back(controller);
            grouped.back().count = std::max(controller.count, 1);
        } else {
            same->count += std::max(controller.count, 1);
        }
    }
    return grouped;
}

bool ApplyAssignment(trg::SettingsStore& settings, uint64_t key, int request) {
    DcpPadRequests saved = Saved(settings);
    if (!dcp_pad_assign_set(&saved, key, request)) {
        return false;
    }
    Store(settings, saved);
    return true;
}

size_t ForgetAbsentAssignments(trg::SettingsStore& settings, const std::vector<DetectedController>& detected) {
    DcpPadRequests saved = Saved(settings);
    size_t forgotten = 0;
    for (const DcpPadRequest& entry : std::vector<DcpPadRequest>(saved.entries, saved.entries + saved.count)) {
        const bool present = std::any_of(detected.begin(), detected.end(),
                                         [&](const DetectedController& controller) { return controller.key == entry.key; });
        if (!present && dcp_pad_assign_set(&saved, entry.key, DCP_PAD_REQUEST_AUTO)) {
            ++forgotten;
        }
    }
    if (forgotten > 0) {
        Store(settings, saved);
    }
    return forgotten;
}

void DrawControllerAssignments(trg::Ui& ui, const std::vector<DetectedController>& detected,
                               std::vector<AssignmentControl>* controls) {
    trg::SettingsStore& settings = ui.settings();
    const DcpPadRequests saved = Saved(settings);
    ui.Help(kHelp);
    if (detected.empty()) {
        ui.Info("Detected controllers", "None. Connect a controller to assign it a player.");
    }
    int asking[5] = {};
    for (size_t i = 0; i < detected.size(); ++i) {
        const DetectedController& controller = detected[i];
        const int request = dcp_pad_assign_lookup(&saved, controller.key);
        if (request > 0) {
            ++asking[request];
        }
        int same_name = 0;
        for (size_t j = 0; j < i; ++j) {
            same_name += detected[j].name == controller.name;
        }
        const std::string label =
            FitLabel(ui, controller.name) + (same_name ? " (" + std::to_string(same_name + 1) + ")" : std::string());
        ui.Row(label.c_str(), ModelText(controller).c_str());
        char key_text[17];
        dcp_pad_assign_key_text(controller.key, key_text);
        ImGui::PushID(key_text);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (controls) {
            const ImVec2 at = ImGui::GetCursorScreenPos();
            controls->push_back({controller.key, at.x, at.y, at.x + ImGui::GetContentRegionAvail().x, at.y + ImGui::GetFrameHeight()});
        }
        if (ImGui::BeginCombo("##assignment", Tr(dcp_pad_request_label(request)))) {
            for (const int option : kRequests) {
                const bool selected = option == request;
                if (ImGui::Selectable(Tr(dcp_pad_request_label(option)), selected) && !selected &&
                    !ApplyAssignment(settings, controller.key, option)) {
                    ui.SetStatus("The list of saved assignments is full. Forget the ones that are not connected first.");
                }
                if (selected) {
                    ImGui::SetItemDefaultFocus();
                }
            }
            ImGui::EndCombo();
        }
        ImGui::PopID();
    }
    if (std::any_of(std::begin(asking), std::end(asking), [](int players) { return players > 1; })) {
        ui.Help(kConflictHelp);
    }
    size_t absent = 0;
    for (size_t i = 0; i < saved.count; ++i) {
        absent += std::none_of(detected.begin(), detected.end(),
                               [&](const DetectedController& c) { return c.key == saved.entries[i].key; });
    }
    if (absent > 0) {
        const std::string help = std::to_string(absent) + " " + Tr(kAbsentHelp);
        if (ui.ConfirmRow("Saved assignments", help.c_str(), "Forget", "Forget the assignments of controllers that are not connected?",
                          "Forget")) {
            ForgetAbsentAssignments(settings, detected);
            ui.SetStatus("Forgot the assignments of controllers that are not connected.");
        }
    }
}

} // namespace dcp
