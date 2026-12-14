#include "android_storage_page.h"

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <utility>

#include <imgui.h>

#include "file_browser.h"
#include "localization/ui_text.h"
#include "mobile_dialog.h"

namespace dcp {
namespace {

namespace storage = android::storage;

constexpr char kSavesStay[] = "Your saves and settings will remain on internal storage";
constexpr char kManagedFolder[] =
    "Game files are kept in a folder managed by the app and are normally removed when the app is uninstalled.";
constexpr double kRateSeconds = 20.0;

std::string Phrase(const std::string& english) { return TrValue(english); }

std::string FreeText(uint64_t bytes) { return Phrase(FormatSize(bytes) + " free"); }

std::string UsageText(const storage::Volume& volume) {
    if (!volume.total) return {};
    const uint64_t used = volume.total - std::min(volume.free, volume.total);
    return Phrase(FormatSize(used) + " used") + " " + Phrase("of " + FormatSize(volume.total));
}

std::string Duration(double seconds) {
    const long long whole = static_cast<long long>(seconds + 0.5);
    char text[48];
    if (whole >= 3600) {
        std::snprintf(text, sizeof(text), "%lld h %lld min", whole / 3600, (whole / 60) % 60);
    } else if (whole >= 60) {
        std::snprintf(text, sizeof(text), "%lld min", (whole + 30) / 60);
    } else {
        std::snprintf(text, sizeof(text), "%lld s", whole);
    }
    return text;
}

void DrawVolumeIcon(ImDrawList* draw, storage::VolumeKind kind, ImVec2 at, float size, ImU32 color) {
    const float line = std::max(1.0f, size * 0.07f);
    if (kind == storage::VolumeKind::kInternal) {
        const ImVec2 min(at.x + size * 0.24f, at.y + size * 0.06f), max(at.x + size * 0.76f, at.y + size * 0.94f);
        draw->AddRect(min, max, color, size * 0.1f, 0, line);
        draw->AddLine(ImVec2(at.x + size * 0.42f, max.y - size * 0.12f), ImVec2(at.x + size * 0.58f, max.y - size * 0.12f),
                      color, line);
        return;
    }
    if (kind == storage::VolumeKind::kUsb) {
        draw->AddRect(ImVec2(at.x + size * 0.28f, at.y + size * 0.34f), ImVec2(at.x + size * 0.72f, at.y + size * 0.94f),
                      color, size * 0.08f, 0, line);
        draw->AddRect(ImVec2(at.x + size * 0.36f, at.y + size * 0.08f), ImVec2(at.x + size * 0.64f, at.y + size * 0.34f),
                      color, 0.0f, 0, line);
        return;
    }
    const float left = at.x + size * 0.2f, right = at.x + size * 0.8f, top = at.y + size * 0.06f;
    const float bottom = at.y + size * 0.94f, cut = size * 0.2f;
    const ImVec2 outline[] = {{left, top}, {right - cut, top}, {right, top + cut}, {right, bottom}, {left, bottom}};
    draw->AddPolyline(outline, 5, color, ImDrawFlags_Closed, line);
    for (int i = 0; i < 3; ++i) {
        const float x = left + size * (0.12f + 0.13f * float(i));
        draw->AddLine(ImVec2(x, top + size * 0.12f), ImVec2(x, top + size * 0.3f), color, line);
    }
}

// A label and its value on one line when they fit, else the value under it.
void ValueLine(const char* label, const std::string& value, const trg::Theme& theme, const ImVec4* color = nullptr) {
    ImGui::PushStyleColor(ImGuiCol_Text, theme.dim);
    ImGui::TextUnformatted(Tr(label));
    ImGui::PopStyleColor();
    const float width = ImGui::CalcTextSize(value.c_str()).x;
    const float room = ImGui::GetContentRegionAvail().x;
    if (ImGui::CalcTextSize(Tr(label)).x + width + ImGui::GetFontSize() <= room) {
        ImGui::SameLine(ImGui::GetCursorPosX() + room - width);
    }
    if (color) ImGui::PushStyleColor(ImGuiCol_Text, *color);
    ImGui::TextWrapped("%s", value.c_str());
    if (color) ImGui::PopStyleColor();
}

void Note(const std::string& text, const ImVec4& color) {
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

// Two buttons side by side, the second accented; 1 for the first, 2 for the second.
int ButtonPair(const char* first, const char* second, bool second_enabled, float height, const trg::Theme& theme,
               bool focus_second) {
    const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    int pressed = 0;
    if (ImGui::Button(Tr(first), ImVec2(half, height))) pressed = 1;
    ImGui::SameLine();
    ImGui::BeginDisabled(!second_enabled);
    const std::pair<ImGuiCol, ImVec4> accent[] = {{ImGuiCol_Button, theme.accent},
                                                  {ImGuiCol_ButtonHovered, theme.accent_hot},
                                                  {ImGuiCol_ButtonActive, theme.accent},
                                                  {ImGuiCol_Text, theme.on_accent}};
    for (const auto& [slot, color] : accent) ImGui::PushStyleColor(slot, color);
    if (ImGui::Button(Tr(second), ImVec2(-FLT_MIN, height))) pressed = 2;
    if (focus_second && second_enabled) ImGui::SetItemDefaultFocus();
    ImGui::PopStyleColor(static_cast<int>(std::size(accent)));
    ImGui::EndDisabled();
    return pressed;
}

std::string Unusable(const storage::Destination& destination) {
    if (!destination.volume->writable) return Tr("Read-only");
    if (destination.file_too_large) return Tr("Cannot hold a game file of 4 GB or more (FAT32)");
    if (destination.missing) return Phrase(FormatSize(destination.missing) + " more space needed");
    return {};
}

} // namespace

AndroidStoragePage::AndroidStoragePage(std::filesystem::path game_dir, Log log,
                                       std::function<bool(const std::filesystem::path&)> probe)
    : game_dir_(std::move(game_dir)), log_(std::move(log)), probe_(std::move(probe)) {
    location_ = storage::Resolve(game_dir_);
}

AndroidStoragePage::~AndroidStoragePage() {
    if (measuring_.valid()) measuring_.wait();
}

void AndroidStoragePage::SetVolumes(std::vector<storage::Volume> volumes) {
    std::stable_sort(volumes.begin(), volumes.end(), [](const storage::Volume& a, const storage::Volume& b) {
        return (a.id == storage::kInternalId) > (b.id == storage::kInternalId);
    });
    volumes_ = std::move(volumes);
    probes_.clear();
    Refresh(installed_);
}

void AndroidStoragePage::Refresh(bool installed) {
    installed_ = installed;
    location_ = storage::Resolve(game_dir_, volumes_.empty() ? nullptr : &volumes_);
    if (volumes_.empty()) {
        storage::Volume internal;
        internal.id = storage::kInternalId;
        internal.app_dir = game_dir_;
        std::error_code ec;
        const std::filesystem::space_info space = std::filesystem::space(game_dir_, ec);
        if (!ec) {
            internal.total = space.capacity;
            internal.free = space.available;
        }
        fallback_ = {internal};
    }
    retired_ = storage::RetiredCopies(game_dir_, volumes_, false);
    if (!measuring_.valid()) size_.reset();
}

std::string AndroidStoragePage::LocationName() const {
    const storage::Volume* volume = storage::FindVolume(volumes(), location_.record.volume);
    return Tr(volume ? storage::VolumeName(*volume)
                     : storage::VolumeName(location_.record.kind, location_.record.label));
}

std::filesystem::path AndroidStoragePage::HomeOf(const storage::Volume& volume) const {
    return volume.id == storage::kInternalId ? game_dir_ : volume.app_dir;
}

const AndroidStoragePage::Probe& AndroidStoragePage::ProbeOf(const storage::Volume& volume) {
    auto found = probes_.find(volume.id);
    if (found != probes_.end()) return found->second;
    Probe probe;
    const std::filesystem::path home = HomeOf(volume);
    std::error_code ec;
    if (volume.id == storage::kInternalId) std::filesystem::create_directories(home, ec);
    probe.links = probe_ && probe_(home);
    probe.fs = storage::FileSystemOf(home, volume.id);
    if (log_) {
        log_("game storage: " + storage::LogName(volume.kind, volume.id) + " hard links " + (probe.links ? "yes" : "no") +
             ", file system " + (probe.fs == storage::FileSystem::kFat         ? "FAT"
                                 : probe.fs == storage::FileSystem::kUnlimited ? "large files"
                                                                               : "unknown"));
    }
    return probes_.emplace(volume.id, probe).first->second;
}

std::vector<storage::Destination> AndroidStoragePage::Plan(const storage::SpaceNeed& need, bool include_current) {
    std::vector<storage::Destination> list;
    for (const storage::Volume& volume : volumes()) {
        if (!include_current && location_.available() && volume.id == location_.record.volume) continue;
        const Probe& probe = ProbeOf(volume);
        list.push_back(storage::PlanDestination(volume, need, probe.links, probe.fs));
    }
    return list;
}

void AndroidStoragePage::Offer(const StorageOffer& offer) {
    offer_ = offer;
    open_offer_ = true;
    offer_reason_.clear();
    std::vector<storage::Destination> list = Plan(offer.need, true);
    if (installed_ && location_.available()) {
        offer_choice_ = 0;
        for (size_t i = 0; i < list.size(); ++i) {
            if (list[i].volume->id == location_.record.volume) offer_choice_ = i;
        }
    } else {
        offer_choice_ = storage::InitialChoice(list, storage::ReadDefault(game_dir_), offer_reason_);
    }
    if (log_) {
        for (const storage::Destination& d : list) {
            log_("game storage: offer " + storage::LogName(d.volume->kind, d.volume->id) + ", required " +
                 std::to_string(d.required >> 20) + " MiB, free " + std::to_string(d.volume->free >> 20) + " MiB" +
                 (d.usable() ? "" : ", not usable"));
        }
    }
}

bool AndroidStoragePage::VolumeCard(const storage::Destination& destination, bool selected, float height,
                                    const char* note) {
    const storage::Volume& volume = *destination.volume;
    const trg::Theme& theme = *theme_;
    ImGui::PushID(volume.id.c_str());
    const float font = ImGui::GetFontSize();
    const float pad = font * 0.6f;
    const float icon = font * 2.0f;
    const float width = ImGui::GetContentRegionAvail().x;
    const float text_width = std::max(font * 4.0f, width - icon - pad * 3.0f);
    ImFont* regular = ImGui::GetFont();
    ImFont* bold = fonts_ && fonts_->semibold ? fonts_->semibold : regular;
    const std::string name = Tr(storage::VolumeName(volume));
    const std::string free = FreeText(volume.free);
    const std::string usage = UsageText(volume);
    const std::string remark = note ? std::string(note) : std::string();
    const auto measure = [&](ImFont* f, const std::string& text) {
        return text.empty() ? 0.0f : f->CalcTextSizeA(font, FLT_MAX, text_width, text.c_str()).y;
    };
    const float bar = volume.total ? font * 0.35f : 0.0f;
    const float content = measure(bold, name) + measure(regular, remark) + measure(regular, free) +
                          measure(regular, usage) + (bar > 0.0f ? bar + pad * 0.6f : 0.0f);
    const float card = std::max(height, content + pad * 2.0f);
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::Selectable("##volume", selected, ImGuiSelectableFlags_None, ImVec2(width, card));
    const bool hot = ImGui::IsItemHovered() || ImGui::IsItemFocused();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 max(min.x + width, min.y + card);
    draw->AddRectFilled(min, max, ImGui::GetColorU32(selected ? theme.frame_active : hot ? theme.frame_hot : theme.frame),
                        font * 0.4f);
    draw->AddRect(min, max, ImGui::GetColorU32(selected ? theme.accent : theme.border_panel), font * 0.4f, 0,
                  selected ? 2.0f : 1.0f);
    DrawVolumeIcon(draw, volume.kind, ImVec2(min.x + pad, min.y + pad), icon,
                   ImGui::GetColorU32(selected ? theme.accent : theme.text));
    float y = min.y + pad;
    const float x = min.x + pad * 2.0f + icon;
    const auto line = [&](ImFont* f, const std::string& text, const ImVec4& color) {
        if (text.empty()) return;
        draw->AddText(f, font, ImVec2(x, y), ImGui::GetColorU32(color), text.c_str(), nullptr, text_width);
        y += measure(f, text);
    };
    line(bold, name, theme.text);
    line(regular, remark, destination.usable() ? theme.dim : theme.warn_dot);
    line(regular, free, theme.text);
    line(regular, usage, theme.dim);
    if (bar > 0.0f) {
        y += pad * 0.3f;
        const float used = 1.0f - float(double(std::min(volume.free, volume.total)) / double(volume.total));
        draw->AddRectFilled(ImVec2(x, y), ImVec2(x + text_width, y + bar), ImGui::GetColorU32(theme.border_panel), bar);
        draw->AddRectFilled(ImVec2(x, y), ImVec2(x + text_width * std::clamp(used, 0.02f, 1.0f), y + bar),
                            ImGui::GetColorU32(destination.usable() ? theme.accent : theme.warn_dot), bar);
    }
    ImGui::PopID();
    return clicked;
}

void AndroidStoragePage::Destinations(std::vector<storage::Destination>& list, size_t& selected, float height) {
    for (size_t i = 0; i < list.size(); ++i) {
        const storage::Destination& destination = list[i];
        std::string note = Unusable(destination);
        if (note.empty()) {
            note = destination.volume->id == storage::kInternalId ? Tr("Recommended")
                   : destination.volume->removable                 ? Tr("Removable storage")
                                                                   : std::string();
        }
        ImGui::BeginDisabled(!destination.usable());
        if (VolumeCard(destination, i == selected, height, note.empty() ? nullptr : note.c_str())) selected = i;
        if (i == selected && destination.usable() && ImGui::IsWindowAppearing()) ImGui::SetItemDefaultFocus();
        ImGui::EndDisabled();
    }
}

StorageDecision AndroidStoragePage::InstallDialog(trg::Ui& ui, std::string& volume_id) {
    if (!offer_) return StorageDecision::kNone;
    // An answer is still owed when the popup was closed without one (the page was left).
    if (!open_offer_ && !ImGui::IsPopupOpen("##install_game")) open_offer_ = true;
    theme_ = &ui.theme();
    fonts_ = &ui.fonts();
    StorageDecision decision = StorageDecision::kNone;
    const trg::Theme& theme = ui.theme();
    const StorageOffer offer = *offer_;
    const bool fixed = installed_ && location_.available();
    std::vector<storage::Destination> list = Plan(offer.need, true);
    if (fixed) {
        std::erase_if(list, [&](const storage::Destination& d) { return d.volume->id != location_.record.volume; });
        offer_choice_ = 0;
    }
    offer_choice_ = std::min(offer_choice_, list.empty() ? size_t(0) : list.size() - 1);
    MobileContentDialog(
        "##install_game", std::exchange(open_offer_, false), Tr("Install Game"),
        MobileDialogStyleFor(theme, ui.fonts(), ui.scale()),
        [&](float height) {
            ImGui::PushFont(ui.fonts().semibold, ImGui::GetFontSize());
            ImGui::TextWrapped("%s", offer.title.empty() ? "Dragon's Crown Pro" : offer.title.c_str());
            ImGui::PopFont();
            ValueLine("Region", offer.region, theme);
            ValueLine("Version", offer.version + (offer.update ? std::string(" ") + Tr("(update)") : std::string()),
                      theme);
            ValueLine("Title ID", offer.title_id, theme);
            if (offer.base_missing) {
                Note(Tr("This update needs its base game. Install the base game first, then the update."),
                     theme.warn_dot);
                if (ImGui::Button(Tr("Close"), ImVec2(-FLT_MIN, height))) decision = StorageDecision::kCancel;
                return decision != StorageDecision::kNone;
            }
            if (offer.installed) {
                Note(Phrase("This version is already installed in " + LocationName() + "."), theme.text);
                Note(Tr(kSavesStay), theme.dim);
                const int pressed = ButtonPair("Keep Installation", "Reinstall", true, height, theme, false);
                if (pressed == 1) decision = StorageDecision::kCancel;
                if (pressed == 2) decision = StorageDecision::kReinstall;
                return decision != StorageDecision::kNone;
            }
            ImGui::PushFont(ui.fonts().semibold, ImGui::GetFontSize());
            ImGui::TextUnformatted(Tr("Installation Location"));
            ImGui::PopFont();
            if (fixed) {
                Note(Phrase("Installed versions stay together, so this goes to " + LocationName() +
                            ". Use Move Game Installation to change it."),
                     theme.dim);
            } else if (!offer_reason_.empty()) {
                Note(Phrase(offer_reason_), theme.dim);
            }
            if (list.empty()) {
                Note(Tr("No storage is available."), theme.warn_dot);
                if (ImGui::Button(Tr("Close"), ImVec2(-FLT_MIN, height))) decision = StorageDecision::kCancel;
                return decision != StorageDecision::kNone;
            }
            Destinations(list, offer_choice_, height);
            const storage::Destination& chosen = list[offer_choice_];
            ValueLine("Required space", FormatSize(chosen.required), theme);
            if (chosen.missing) {
                ValueLine("More space needed", FormatSize(chosen.missing), theme, &theme.warn_dot);
            } else {
                ValueLine("Space remaining after installation", FormatSize(chosen.remaining), theme);
            }
            if (chosen.file_too_large) {
                Note(Tr("A game file is 4 GB or larger and this storage uses FAT32, which cannot hold it. Choose "
                        "another location."),
                     theme.warn_dot);
            }
            if (!location_.available() && !location_.legacy) {
                Note(Phrase("The installation on " + LocationName() + " is kept and is not transferred. You can "
                            "remove it when that storage is available again."),
                     theme.dim);
            }
            Note(Tr(kSavesStay), theme.dim);
            Note(Tr(kManagedFolder), theme.dim);
            const int pressed = ButtonPair("Cancel", "Install Game", chosen.usable(), height, theme, true);
            if (pressed == 1) decision = StorageDecision::kCancel;
            if (pressed == 2) {
                decision = StorageDecision::kInstall;
                volume_id = chosen.volume->id;
            }
            return decision != StorageDecision::kNone;
        },
        [&] { decision = StorageDecision::kCancel; });
    if (decision != StorageDecision::kNone) {
        if (log_) {
            log_(std::string("game storage: install confirmation ") +
                 (decision == StorageDecision::kInstall     ? "accepted for " + volume_id
                  : decision == StorageDecision::kReinstall ? "chose Reinstall"
                                                            : "cancelled"));
        }
        offer_.reset();
    }
    return decision;
}

void AndroidStoragePage::StartMeasure() {
    if (measuring_.valid() || !location_.available()) return;
    measuring_ = std::async(std::launch::async, [root = location_.record.root] { return storage::MeasureInstallation(root); });
}

void AndroidStoragePage::DefaultRow(trg::Ui& ui, bool busy) {
    const std::string current = storage::ReadDefault(game_dir_);
    std::vector<std::pair<std::string, std::string>> options = {{storage::kAskEveryTime, Tr("Ask every time")}};
    bool listed = current == storage::kAskEveryTime;
    for (const storage::Volume& volume : volumes()) {
        options.emplace_back(volume.id, Tr(storage::VolumeName(volume)));
        listed = listed || volume.id == current;
    }
    if (!listed) options.emplace_back(current, Tr("Saved storage (not available now)"));
    std::string shown = options.front().second;
    for (const auto& [id, label] : options) {
        if (id == current) shown = label;
    }
    ui.Row("Default Installation Location", "Selected first for new installations. Every installation still asks.");
    ImGui::BeginDisabled(busy);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##default_location", shown.c_str())) {
        for (const auto& [id, label] : options) {
            if (ImGui::Selectable(label.c_str(), id == current) && id != current) {
                std::string error;
                if (!storage::WriteDefault(game_dir_, id, error) && log_) log_("game storage: " + error);
                else if (log_) log_("game storage: default location " + id);
            }
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
}

void AndroidStoragePage::Rows(trg::Ui& ui, bool busy) {
    theme_ = &ui.theme();
    fonts_ = &ui.fonts();
    if (measuring_.valid() && measuring_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        size_ = measuring_.get();
    }
    if (!size_ && installed_) StartMeasure();
    ui.Heading("Game Storage");
    const storage::Volume* volume = storage::FindVolume(volumes(), location_.record.volume);
    std::string where = LocationName();
    if (!location_.available()) where += " (" + std::string(Tr("unavailable")) + ")";
    const std::string size = !installed_ ? std::string(Tr("Not installed"))
                             : size_     ? FormatSize(size_->bytes)
                                         : std::string(Tr("Calculating..."));
    const std::string free = volume && location_.available() ? FormatSize(volume->free) : std::string(Tr("Unknown"));
    ui.InfoGrid({{Tr("Installation Location"), where}, {Tr("Installed game size"), size}, {Tr("Available space"), free}});
    bool other = false;
    if (installed_ && size_ && location_.available()) {
        for (const storage::Volume& candidate : volumes()) other = other || candidate.id != location_.record.volume;
    }
    const bool pending = storage::MovePending(game_dir_);
    ImGui::BeginDisabled(busy || !other || pending);
    if (ui.ButtonRow("Move Game Installation",
                     "Moves every installed version together, without the original package. Your saves and settings "
                     "stay on internal storage.",
                     "Move...")) {
        move_choice_ = 0;
        open_move_ = true;
    }
    ImGui::EndDisabled();
    if (pending) {
        ui.EndRows();
        ui.Help(Tr("An earlier move was interrupted. It is finished when its storage is available."));
    }
    RetiredRows(ui, busy);
    DefaultRow(ui, busy);
    ui.EndRows();
    ui.Help(Tr(kManagedFolder));
    MoveDialog(ui);
}

void AndroidStoragePage::MoveDialog(trg::Ui& ui) {
    if (!open_move_ && !ImGui::IsPopupOpen("##move_game")) return;
    const trg::Theme& theme = ui.theme();
    std::vector<storage::Destination> list;
    if (size_) {
        for (const storage::Volume& volume : volumes()) {
            if (volume.id == location_.record.volume) continue;
            const Probe& probe = ProbeOf(volume);
            storage::SpaceNeed need;
            need.payload = probe.links ? size_->unique : size_->bytes;
            need.largest_file = size_->largest;
            storage::Destination destination = storage::PlanDestination(volume, need, probe.links, probe.fs);
            list.push_back(destination);
        }
    }
    if (move_choice_ >= list.size()) move_choice_ = 0;
    for (size_t i = 0; i < list.size(); ++i) {
        if (!list[move_choice_].usable() && list[i].usable()) move_choice_ = i;
    }
    MobileContentDialog(
        "##move_game", std::exchange(open_move_, false), Tr("Move Game Installation"),
        MobileDialogStyleFor(theme, ui.fonts(), ui.scale()),
        [&](float height) {
            ValueLine("From", LocationName(), theme);
            ImGui::PushStyleColor(ImGuiCol_Text, theme.dim);
            ImGui::TextUnformatted(Tr("To"));
            ImGui::PopStyleColor();
            if (list.empty()) {
                Note(Tr("No other storage is available."), theme.warn_dot);
                return ImGui::Button(Tr("Close"), ImVec2(-FLT_MIN, height));
            }
            Destinations(list, move_choice_, height);
            const storage::Destination& chosen = list[move_choice_];
            ValueLine("Game size", size_ ? FormatSize(size_->bytes) : std::string(), theme);
            ValueLine("Required space", FormatSize(chosen.required), theme);
            Note(Tr(kSavesStay), theme.dim);
            Note(Tr("The game stays where it is until the copy is complete and verified."), theme.dim);
            const int pressed = ButtonPair("Cancel", "Move Game", chosen.usable(), height, theme, true);
            if (pressed == 2) move_request_ = chosen.volume->id;
            return pressed != 0;
        });
}

// Only an explicit reinstall: the files on the absent storage cannot be transferred, and they are never deleted here.
void AndroidStoragePage::ChangeDialog(trg::Ui& ui) {
    if (!open_change_ && !ImGui::IsPopupOpen("##change_location")) return;
    const trg::Theme& theme = ui.theme();
    MobileContentDialog(
        "##change_location", std::exchange(open_change_, false), Tr("Change Location"),
        MobileDialogStyleFor(theme, ui.fonts(), ui.scale()),
        [&](float height) {
            Note(Tr("The game files on the missing storage cannot be moved while it is absent. To play now, install "
                    "the game again from its package or folder and choose the new location before anything is "
                    "written."),
                 theme.text);
            Note(Tr("The installation on the missing storage is not deleted. It stays the active one until the new "
                    "installation is complete, and you can remove it later when that storage is back."),
                 theme.dim);
            Note(Tr(kSavesStay), theme.dim);
            const int pressed = ButtonPair("Cancel", "Install Again...", true, height, theme, true);
            if (pressed == 2) change_request_ = true;
            return pressed != 0;
        });
}

void AndroidStoragePage::RetiredRows(trg::Ui& ui, bool busy) {
    for (const storage::RetiredCopy& copy : retired_) {
        const storage::Volume* volume = storage::FindVolume(volumes(), copy.record.volume);
        const std::string name =
            Tr(volume ? storage::VolumeName(*volume) : storage::VolumeName(copy.record.kind, copy.record.label));
        if (!copy.present) {
            ui.EndRows();
            ui.Help(Phrase("An earlier installation is kept on " + name +
                           ", which is not available. It can be removed when that storage is back.")
                        .c_str());
            continue;
        }
        const std::string help = Phrase("An earlier installation is kept on " + name +
                                        ". Removing it frees its space; your saves and settings are not affected.");
        const std::string question =
            std::string(Tr("Remove the old copy of the game?")) + "\n\n" + help;
        // A table pushes its own ID: each copy's rows must open and close inside that copy's ID.
        ui.EndRows();
        ImGui::PushID(copy.record.storage_id.c_str());
        ImGui::BeginDisabled(busy);
        if (ui.ConfirmRow("Old game copy", help.c_str(), "Remove...", question.c_str(), "Remove Old Copy")) {
            retired_request_ = copy.record.storage_id;
        }
        ImGui::EndDisabled();
        ui.EndRows();
        ImGui::PopID();
    }
}

void AndroidStoragePage::UnavailableCard(trg::Ui& ui) {
    theme_ = &ui.theme();
    fonts_ = &ui.fonts();
    const bool sd = location_.record.kind == storage::VolumeKind::kSdCard;
    std::string detail = location_.state == storage::State::kMismatch
                             ? Tr("The storage at the game's location does not hold this game installation.")
                         : location_.state == storage::State::kInvalid
                             ? Tr("The game storage setting cannot be read.")
                         : sd ? Tr("The SD card containing your game installation is not available.")
                              : Tr("The storage containing your game installation is not available.");
    detail += std::string(" ") + Tr("Your saves and settings remain on internal storage");
    ui.StatusCard(trg::Status::kAttention, Tr("Game storage unavailable"), detail.c_str());
    const float height = MobileDialogStyleFor(ui.theme(), ui.fonts(), ui.scale()).touch_height;
    const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    if (ImGui::Button(Tr("Retry"), ImVec2(half, height))) retry_ = true;
    ImGui::SameLine();
    if (ImGui::Button(Tr("Change Location"), ImVec2(-FLT_MIN, height))) open_change_ = true;
    ChangeDialog(ui);
}

bool AndroidStoragePage::MoveProgress(trg::Ui& ui, const MoveMeter& meter, double now) {
    const int stage = meter.stage.load();
    const uint64_t done = meter.done.load(), total = meter.total.load();
    if (done < rate_done_ || rate_at_ < 0.0) {
        rate_at_ = now;
        rate_done_ = done;
        rate_ = 0.0;
    } else if (now - rate_at_ >= 1.0) {
        const double interval = now - rate_at_;
        const double sample = double(done - rate_done_) / interval;
        rate_ = rate_ > 0.0 ? rate_ + (sample - rate_) * (1.0 - std::exp(-interval / kRateSeconds)) : sample;
        rate_at_ = now;
        rate_done_ = done;
    }
    const float fraction = total ? float(double(done) / double(total)) : -1.0f;
    const char* name = Tr(storage::MoveStageName(static_cast<storage::MoveStage>(std::clamp(stage, 1, 5))));
    char label[160];
    if (fraction >= 0.0f) {
        std::snprintf(label, sizeof(label), "%s %.0f%%", name, double(fraction) * 100.0);
    } else {
        std::snprintf(label, sizeof(label), "%s", name);
    }
    const float cancel = ImGui::CalcTextSize(Tr("Cancel")).x + ImGui::GetStyle().FramePadding.x * 4.0f;
    ImGui::ProgressBar(fraction >= 0.0f ? fraction : -float(ImGui::GetTime()),
                       ImVec2(-(cancel + ImGui::GetStyle().ItemSpacing.x), 0), label);
    ImGui::SameLine();
    const bool cancelled = ImGui::Button(Tr("Cancel"), ImVec2(-FLT_MIN, 0));
    if (total) {
        std::string text = FormatSize(done) + " / " + FormatSize(total);
        if (rate_ > 0.0) {
            text += "  \xC2\xB7  " + FormatSize(uint64_t(rate_)) + "/s";
            if (done < total) text += "  \xC2\xB7  " + Phrase("about " + Duration(double(total - done) / rate_) + " left");
        }
        ui.Help(text.c_str());
    }
    return cancelled;
}

std::optional<std::string> AndroidStoragePage::TakeMoveRequest() { return std::exchange(move_request_, std::nullopt); }

bool AndroidStoragePage::TakeLocationChange() { return std::exchange(change_request_, false); }

std::optional<std::string> AndroidStoragePage::TakeRetiredRemoval() {
    return std::exchange(retired_request_, std::nullopt);
}

bool AndroidStoragePage::TakeRetry() { return std::exchange(retry_, false); }

} // namespace dcp
