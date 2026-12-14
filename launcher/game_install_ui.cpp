#include "game_install_ui.h"

#include <cfloat>
#include <utility>

#include <imgui.h>

#include "localization/ui_text.h"

namespace dcp {
namespace {

bool DestructiveButton(const char* label, ImVec2 size) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.55f, 0.16f, 0.16f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.68f, 0.20f, 0.20f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.45f, 0.12f, 0.12f, 1.0f));
    const bool clicked = ImGui::Button(Tr(label), size);
    ImGui::PopStyleColor(3);
    return clicked;
}

std::string WithVersion(const char* format, const GameBuild& build) {
    std::string text = Tr(format);
    if (const size_t slot = text.find("{version}"); slot != std::string::npos) {
        text.replace(slot, sizeof("{version}") - 1, BuildDisplayName(build));
    }
    return text;
}

} // namespace

std::optional<InstallSelection> InstallSourceMenu(bool open, PackageKind kind, const InstallSourceDialog* dialog) {
    const char* popup = kind == PackageKind::kUpdate ? "update_source" : "install_source";
    if (dialog) {
        const bool update = kind == PackageKind::kUpdate;
        const MobileChoice choices[] = {{InstallSourceLabel(InstallSource::kPackage), ChoiceIcon::kFile},
                                        {InstallSourceLabel(InstallSource::kFolder), ChoiceIcon::kFolder}};
        const char* title = update ? "Install update" : dialog->reinstall ? "Reinstall game" : "Install game";
        const char* text = update ? "Choose the update package (.pkg), or the folder it was extracted to."
                                  : "Choose the game's PS4 package (.pkg), or the folder it was extracted to.";
        const auto chosen = MobileChoiceDialog(popup, open, Tr(title), Tr(text), choices, dialog->style);
        if (!chosen || *chosen == kDialogCancelled) return std::nullopt;
        return InstallSelection{*chosen == 0 ? InstallSource::kPackage : InstallSource::kFolder, kind};
    }
    const ImVec2 button_min = ImGui::GetItemRectMin(), button_max = ImGui::GetItemRectMax();
    if (open) ImGui::OpenPopup(popup);
    ImGui::SetNextWindowPos(ImVec2(button_min.x, button_max.y + 4.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSizeConstraints(ImVec2(button_max.x - button_min.x, 0.0f), ImVec2(FLT_MAX, FLT_MAX));
    if (!ImGui::BeginPopup(popup)) return std::nullopt;
    std::optional<InstallSelection> chosen;
    for (const InstallSource source : {InstallSource::kPackage, InstallSource::kFolder}) {
        if (trg::Selectable(InstallSourceLabel(source))) chosen = InstallSelection{source, kind};
        if (source == InstallSource::kPackage) ImGui::SetItemDefaultFocus();
    }
    ImGui::EndPopup();
    return chosen;
}

bool RemoveVersionButton() {
    return DestructiveButton("Remove this version", ImVec2(-FLT_MIN, 0));
}

void RemoveVersionDialog::Request(const GameRoots& roots, const GameBuild& target, bool active,
                                  const char* blocked_reason, std::span<const GameBuild> builds) {
    target_ = &target;
    open_ = true;
    blocked_ = true;
    if (target.layers.size() == 1) {
        const auto dependents = InstalledUpdatesOf(roots, target.title_id, builds);
        if (!dependents.empty()) {
            message_ = WithVersion("{version} is required by the following installed updates:", target) + "\n";
            for (const InstalledUpdate& dependent : dependents) {
                message_ += "\n" + BuildDisplayName(*dependent.build);
            }
            message_ += std::string("\n\n") + Tr("Remove these updates first.");
            return;
        }
    }
    if (blocked_reason) {
        message_ = Tr(blocked_reason);
        return;
    }
    blocked_ = false;
    message_ = WithVersion("Are you sure you want to remove {version}?", target) + "\n\n" +
               Tr("Only this installed version will be removed.") + "\n" + Tr("Your saves and settings will be kept.");
    if (active) {
        message_ += "\n\n";
        if (const GameBuild* fallback = SelectFallbackBuild(roots, target, builds, false)) {
            message_ += WithVersion("{version} will become the active version.", *fallback);
        } else if (InstalledBuilds(roots, builds).size() <= 1) {
            message_ += Tr("The launcher will return to Install game.");
        } else {
            message_ += Tr("The remaining versions need to be reinstalled before you can play.");
        }
    }
}

RemoveVersionChoice RemoveVersionDialog::Draw(float scale) {
    if (!target_) return RemoveVersionChoice::kNone;
    const char* popup = blocked_ ? "##cannot_remove_version" : "##confirm_remove_version";
    if (std::exchange(open_, false)) ImGui::OpenPopup(popup);
    ImGui::SetNextWindowSize(ImVec2(460.0f * scale, 0.0f), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal(popup, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar |
                                                 ImGuiWindowFlags_NoSavedSettings)) {
        if (!ImGui::IsPopupOpen(popup)) {
            target_ = nullptr;
            return blocked_ ? RemoveVersionChoice::kAcknowledged : RemoveVersionChoice::kCancelled;
        }
        return RemoveVersionChoice::kNone;
    }
    const bool dismissed = trg::TouchDismissed();
    ImGui::TextUnformatted(Tr(blocked_ ? "Cannot remove this version" : "Remove this version?"));
    ImGui::Spacing();
    ImGui::TextWrapped("%s", message_.c_str());
    ImGui::Spacing();
    RemoveVersionChoice choice = RemoveVersionChoice::kNone;
    const bool escape = dismissed || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (blocked_) {
        if (ImGui::Button(Tr("OK")) || escape) choice = RemoveVersionChoice::kAcknowledged;
    } else {
        if (ImGui::Button(Tr("Cancel"), ImVec2(120.0f * scale, 0)) || escape) choice = RemoveVersionChoice::kCancelled;
        ImGui::SetItemDefaultFocus();
        ImGui::SameLine();
        if (DestructiveButton("Remove", ImVec2(140.0f * scale, 0))) choice = RemoveVersionChoice::kConfirmed;
    }
    if (choice != RemoveVersionChoice::kNone) {
        ImGui::CloseCurrentPopup();
        target_ = nullptr;
    }
    ImGui::EndPopup();
    return choice;
}

} // namespace dcp
