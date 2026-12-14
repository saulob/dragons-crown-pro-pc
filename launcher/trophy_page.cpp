#include "trophy_page.h"

#include <cfloat>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iterator>
#include <utility>
#include <vector>

#include "dcp_png.h"
#include "localization/ui_text.h"
#include "trg/platform.h"
#include "host.h"
#include "loading_view.h"
#include "utf8.h"
#include "trophies/trophy_notice_draw.h"
#include "trophies/trophy_sound.h"
#include "trophies/trophy_store.h"

namespace fs = std::filesystem;

namespace dcp {
namespace {

constexpr int kIconsPerFrame = 6;
constexpr uintmax_t kMaxIconBytes = 4u << 20;

ImU32 GradeColor(trophies::Grade grade) {
    switch (grade) {
    case trophies::Grade::kPlatinum: return IM_COL32(150, 205, 235, 255);
    case trophies::Grade::kGold: return IM_COL32(232, 190, 64, 255);
    case trophies::Grade::kSilver: return IM_COL32(190, 196, 208, 255);
    case trophies::Grade::kBronze: return IM_COL32(205, 130, 70, 255);
    case trophies::Grade::kUnknown: break;
    }
    return IM_COL32(140, 145, 160, 255);
}

std::string UnlockDate(int64_t unix_seconds) {
    const std::time_t time = static_cast<std::time_t>(unix_seconds);
    std::tm local{};
#ifdef _WIN32
    if (localtime_s(&local, &time) != 0) {
        return {};
    }
#else
    if (!localtime_r(&time, &local)) {
        return {};
    }
#endif
    char text[32];
    std::strftime(text, sizeof(text), "%Y-%m-%d", &local);
    return text;
}

const char* NoListReason(trophies::PackStatus status) {
    if (status == trophies::PackStatus::kNoPack) {
        return Tr("This game folder has no trophy pack. Install the game again.");
    }
    return Tr("The game's trophy pack could not be read. Install the game again.");
}

int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

trophies::notice::Settings NoticeSettings(const trg::SettingsStore& settings) {
    trophies::notice::Settings result;
    for (const trophies::notice::DefaultValue& setting : trophies::notice::kDefaults) {
        trophies::notice::ApplySetting(result, setting.key, settings.Get(setting.key, setting.value));
    }
    return result;
}

} // namespace

TrophyPage::TrophyPage(LauncherHost& host, fs::path user_dir) : host_(host), user_dir_(std::move(user_dir)) {}

TrophyPage::~TrophyPage() = default;

void TrophyPage::SetGame(const fs::path& app0) {
    if (app0 != app0_) {
        app0_ = app0;
        content_.reset();
    }
}

void TrophyPage::Invalidate() {
    content_.reset();
}

ImTextureID TrophyPage::Texture(const fs::path& path) {
    const auto cached = icons_.find(path);
    if (cached != icons_.end()) {
        return cached->second;
    }
    ImTextureID texture{};
    std::error_code ec;
    const uintmax_t size = fs::file_size(path, ec);
    if (!ec && size > 0 && size <= kMaxIconBytes) {
        std::ifstream in(path, std::ios::binary);
        const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        DcpPng::Image image;
        if (DcpPng::DecodeRgba(bytes.data(), bytes.size(), image)) {
            texture = host_.CreateTexture(image.rgba.data(), image.width, image.height);
        }
    }
    icons_[path] = texture;
    return texture;
}

ImTextureID TrophyPage::Icon(int id) {
    const fs::path path = trophies::TrophyIconPath(user_dir_, content_->np_comm_id, id);
    const auto cached = icons_.find(path);
    if (cached != icons_.end()) {
        return cached->second;
    }
    if (icons_budget_ <= 0) {
        return ImTextureID{};
    }
    --icons_budget_;
    ImTextureID texture{};
    std::error_code ec;
    const uintmax_t size = fs::file_size(path, ec);
    if (!ec && size > 0 && size <= kMaxIconBytes) {
        std::ifstream in(path, std::ios::binary);
        const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        DcpPng::Image image;
        if (DcpPng::DecodeRgba(bytes.data(), bytes.size(), image)) {
            texture = host_.CreateTexture(image.rgba.data(), image.width, image.height);
        }
    }
    icons_[path] = texture;
    return texture;
}

void TrophyPage::Draw(trg::Ui& ui) {
    const int frame = ImGui::GetFrameCount();
    if (!content_ || frame > last_frame_ + 1) {
        if (!loaded_once_ && !app0_.empty() && !std::exchange(loading_shown_, true)) {
            last_frame_ = frame;
            DrawLoadingView(ui, "Loading Trophies...");
            return;
        }
        loaded_once_ = true;
        content_ = LoadTrophyPage(app0_, user_dir_);
        if (content_->state == TrophyPageState::kList) {
            std::printf("Launcher: trophies %s, %d/%d unlocked\n", content_->np_comm_id.c_str(), content_->view.unlocked,
                        content_->view.total);
        }
    }
    last_frame_ = frame;
    icons_budget_ = kIconsPerFrame;
    DrawBody(ui);
    DrawModals(ui);
    DrawPreview(ui);
}

void TrophyPage::DrawBody(trg::Ui& ui) {
    switch (content_->state) {
    case TrophyPageState::kNoGame:
        ui.Paragraph("Install a supported game to view its trophies.");
        DrawNotifications(ui);
        return;
    case TrophyPageState::kNoList:
        if (content_->pack == trophies::PackStatus::kKeyMissing) {
            DrawKeySetup(ui, "Trophy metadata requires a Trophy Key.",
                         "Dragon's Crown Pro PC does not include or generate this key.",
                         "You can enter your own key or import it from an existing shadPS4 installation.");
        } else if (content_->pack == trophies::PackStatus::kKeyRejected) {
            DrawKeySetup(ui, "The Trophy Key could not decrypt this game's trophy metadata.",
                         "Change the key, import another one, or remove it.", nullptr);
        } else {
            ui.StatusCard(trg::Status::kAttention, "Trophy list unavailable", NoListReason(content_->pack));
        }
        DrawSavedUnlocks(ui);
        DrawNotifications(ui);
        return;
    case TrophyPageState::kList:
        break;
    }
    if (content_->key_configured) {
        DrawKeyRow(ui);
    }
    DrawSummary(ui);
    DrawNotifications(ui);
    const float width = ImGui::GetContentRegionAvail().x;
    for (const trophies::TrophyRow& row : content_->view.rows) {
        ImGui::PushID(row.id);
        DrawRow(ui, row, width);
        ImGui::PopID();
    }
}

void TrophyPage::DrawKeySetup(trg::Ui& ui, const char* title, const char* detail, const char* more) {
    ui.StatusCard(trg::Status::kAttention, title, detail);
    if (more) {
        ui.Paragraph(more);
    }
    ui.Spacer(6);
    if (content_->key_configured) {
        DrawKeyRow(ui);
    } else if (ui.AccentButton("Enter Trophy Key", ImVec2(240 * ui.scale(), 0))) {
        entry_error_.clear();
        modal_ = Modal::kEnter;
        open_modal_ = true;
    }
    if (ImGui::Button(Tr("Import from shadPS4..."), ImVec2(240 * ui.scale(), 0))) {
        ImportKey();
    }
    ui.Spacer(8);
}

void TrophyPage::DrawKeyRow(trg::Ui& ui) {
    const float scale = ui.scale();
    ImGui::PushFont(ui.fonts().semibold, 0.0f);
    ImGui::TextUnformatted(Tr("Trophy Key"));
    ImGui::PopFont();
    ImGui::SameLine(0, 16 * scale);
    ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().dim);
    ImGui::TextUnformatted(Tr("Configured"));
    ImGui::PopStyleColor();
    ImGui::SameLine(0, 24 * scale);
    if (ImGui::Button(Tr("Change..."))) {
        entry_error_.clear();
        modal_ = Modal::kEnter;
        open_modal_ = true;
    }
    ImGui::SameLine();
    if (ImGui::Button(Tr("Remove"))) {
        modal_ = Modal::kRemove;
        open_modal_ = true;
    }
    ui.Spacer(6);
}

void TrophyPage::ShowNotice(std::string text) {
    notice_ = std::move(text);
    modal_ = Modal::kNotice;
    open_modal_ = true;
}

void TrophyPage::ImportKey() {
#ifndef _WIN32
    if (std::system("command -v zenity >/dev/null 2>&1 || command -v kdialog >/dev/null 2>&1") != 0) {
        ShowNotice("No file chooser (zenity or kdialog) is installed, so a key file cannot be imported here. Use Enter Trophy Key instead.");
        return;
    }
#endif
    const std::string chosen = trg::BrowseForFile(Tr("Select a shadPS4 keys.json or config.toml"),
                                                  {{Tr("shadPS4 key files"), "*.json;*.toml"}});
    if (chosen.empty()) {
        return;
    }
    if (const std::optional<trophies::TrophyKey> key = trophies::KeyFromFile(PathFromUtf8(chosen))) {
        OfferKey(*key, trophies::KeySource::kImported);
        return;
    }
    ShowNotice("No valid Trophy Key was found in this file.");
}

void TrophyPage::OfferKey(const trophies::TrophyKey& key, trophies::KeySource source) {
    if (!content_ || !content_->key_configured) {
        StoreKey(key, source);
        return;
    }
    pending_key_ = key;
    pending_source_ = source;
    modal_ = Modal::kReplace;
    open_modal_ = true;
}

void TrophyPage::StoreKey(const trophies::TrophyKey& key, trophies::KeySource source) {
    if (!trophies::StoreTrophyKey(user_dir_, key, source)) {
        ShowNotice("The Trophy Key could not be saved. Check that the user folder can be written.");
        return;
    }
    Invalidate();
}

void TrophyPage::DrawModals(trg::Ui& ui) {
    if (modal_ == Modal::kNone) {
        return;
    }
    const float scale = ui.scale();
    const char* id = "##trophy_key_dialog";
    if (open_modal_) {
        ImGui::OpenPopup(id);
        open_modal_ = false;
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24 * scale, 20 * scale));
    const bool open = ImGui::BeginPopupModal(id, nullptr,
                                             ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar |
                                                 ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleVar();
    if (!open) {
        return;
    }
    const Modal shown = modal_;
    const auto close = [&] {
        modal_ = Modal::kNone;
        std::memset(entry_, 0, sizeof(entry_));
        show_key_ = false;
        pending_key_.reset();
        ImGui::CloseCurrentPopup();
    };
    const ImVec2 button(150 * scale, 0);
    const bool dismissed = trg::TouchDismissed();
    const bool escape = dismissed || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    ImGui::PushFont(ui.fonts().semibold, 0.0f);
    switch (shown) {
    case Modal::kEnter: ImGui::TextUnformatted(Tr("Enter Trophy Key")); break;
    case Modal::kReplace: ImGui::TextUnformatted(Tr("A Trophy Key is already configured. Replace it?")); break;
    case Modal::kRemove: ImGui::TextUnformatted(Tr("Remove the Trophy Key? Your trophies are kept.")); break;
    case Modal::kNotice: ImGui::TextUnformatted(Tr(notice_.c_str())); break;
    case Modal::kNone: break;
    }
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(380 * scale, 6 * scale));
    if (shown == Modal::kEnter) {
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputText("##key", entry_, sizeof(entry_), show_key_ ? 0 : ImGuiInputTextFlags_Password);
        ImGui::Checkbox(Tr("Show key"), &show_key_);
        if (!entry_error_.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().warn_dot);
            ImGui::TextUnformatted(Tr(entry_error_.c_str()));
            ImGui::PopStyleColor();
        }
        ImGui::Dummy(ImVec2(0, 6 * scale));
        if (ui.AccentButton("Save", button)) {
            if (const std::optional<trophies::TrophyKey> key = trophies::ParseKeyHex(entry_)) {
                const trophies::TrophyKey value = *key;
                entry_error_.clear();
                close();
                OfferKey(value, trophies::KeySource::kEntered);
            } else {
                entry_error_ = Tr("Enter exactly 32 hexadecimal characters (0-9, A-F).");
            }
        }
        ImGui::SameLine();
        if (ImGui::Button(Tr("Cancel"), button) || escape) {
            entry_error_.clear();
            close();
        }
    } else if (shown == Modal::kReplace) {
        if (ui.AccentButton("Replace", button)) {
            const std::optional<trophies::TrophyKey> key = pending_key_;
            const trophies::KeySource source = pending_source_;
            close();
            if (key) {
                StoreKey(*key, source);
            }
        }
        ImGui::SameLine();
        if (ImGui::Button(Tr("Cancel"), button) || escape) {
            close();
        }
    } else if (shown == Modal::kRemove) {
        if (ui.AccentButton("Remove", button)) {
            close();
            if (trophies::ClearTrophyKey(user_dir_)) {
                Invalidate();
            } else {
                ShowNotice("The Trophy Key could not be removed. Check that the user folder can be written.");
            }
        }
        ImGui::SameLine();
        if (ImGui::Button(Tr("Cancel"), button) || escape) {
            close();
        }
    } else if (ui.AccentButton("OK", button) || escape) {
        close();
    }
    ImGui::EndPopup();
}

void TrophyPage::DrawSummary(trg::Ui& ui) {
    const trophies::TrophyView& view = content_->view;
    const float scale = ui.scale();
    ImGui::PushFont(ui.fonts().semibold, 0.0f);
    ImGui::Text(Tr("%d / %d unlocked     %d%%"), view.unlocked, view.total, view.percent);
    ImGui::PopFont();
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ui.theme().accent);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ui.theme().frame);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6 * scale);
    ImGui::ProgressBar(view.total > 0 ? static_cast<float>(view.unlocked) / static_cast<float>(view.total) : 0.0f,
                       ImVec2(-FLT_MIN, 10 * scale), "");
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);

    std::string grades;
    for (const trophies::Grade grade : {trophies::Grade::kPlatinum, trophies::Grade::kGold, trophies::Grade::kSilver,
                                        trophies::Grade::kBronze}) {
        const size_t index = static_cast<size_t>(grade);
        if (view.total_by_grade[index] == 0) {
            continue;
        }
        if (!grades.empty()) {
            grades += "     ";
        }
        grades += std::string(Tr(trophies::GradeName(grade))) + " " +
                  std::to_string(view.unlocked_by_grade[index]) + "/" + std::to_string(view.total_by_grade[index]);
    }
    ui.Help(grades.c_str());
    ui.Spacer(6);
}

void TrophyPage::DrawSavedUnlocks(trg::Ui& ui) {
    if (content_->saved_unlocks.empty()) {
        return;
    }
    const trg::Theme& theme = ui.theme();
    const float s = ui.scale();
    ui.Spacer(4);
    ImGui::PushFont(ui.fonts().semibold, 0.0f);
    ImGui::TextUnformatted(Tr("Saved trophies"));
    ImGui::PopFont();
    ui.Paragraph("Names, icons and grades appear once the trophy list can be read.");
    const float width = ImGui::GetContentRegionAvail().x;
    const float height = 38 * s;
    for (const SavedUnlock& saved : content_->saved_unlocks) {
        ImGui::PushID(saved.id);
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height), trg::Col(theme.frame), 8 * s);
        char label[48];
        std::snprintf(label, sizeof(label), "%s %d", Tr("Trophy"), saved.id);
        draw->AddText(ui.fonts().semibold, ImGui::GetFontSize(), ImVec2(origin.x + 14 * s, origin.y + 11 * s),
                      trg::Col(theme.dim), label);
        if (saved.unix_time > 0) {
            const std::string date = std::string(Tr("UNLOCKED")) + "  " + UnlockDate(saved.unix_time);
            const ImVec2 size = ui.fonts().semibold->CalcTextSizeA(ImGui::GetFontSize() * 0.8f, FLT_MAX, 0, date.c_str());
            draw->AddText(ui.fonts().semibold, ImGui::GetFontSize() * 0.8f,
                          ImVec2(origin.x + width - size.x - 14 * s, origin.y + 13 * s), trg::Col(theme.dim), date.c_str());
        }
        ImGui::Dummy(ImVec2(width, height));
        ImGui::PopID();
    }
}

void TrophyPage::DrawRow(trg::Ui& ui, const trophies::TrophyRow& row, float width) {
    const trg::Theme& theme = ui.theme();
    const trg::Fonts& fonts = ui.fonts();
    const float s = ui.scale();
    const float base = ImGui::GetFontSize();
    const float help = trg::layout::kTextHelp * s;
    const float height = 66 * s, icon_size = 50 * s;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 end(origin.x + width, origin.y + height);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(origin, end, trg::Col(row.unlocked ? theme.frame_hot : theme.frame), 10 * s);
    if (row.unlocked) {
        draw->AddRectFilled(origin, ImVec2(origin.x + 4 * s, end.y), trg::Col(theme.accent), 10 * s,
                            ImDrawFlags_RoundCornersLeft);
    }
    ImGui::Selectable("##trophy", false, 0, ImVec2(width, height));

    const ImVec2 icon_min(origin.x + 14 * s, origin.y + (height - icon_size) * 0.5f);
    const ImVec2 icon_max(icon_min.x + icon_size, icon_min.y + icon_size);
    const ImTextureID texture = row.masked ? ImTextureID{} : Icon(row.id);
    if (texture != ImTextureID{}) {
        draw->AddImageRounded(ImTextureRef(texture), icon_min, icon_max, ImVec2(0, 0), ImVec2(1, 1),
                              row.unlocked ? IM_COL32_WHITE : IM_COL32(105, 110, 125, 200), 8 * s);
    } else {
        draw->AddRectFilled(icon_min, icon_max, trg::Col(theme.frame_active), 8 * s);
        draw->AddRect(icon_min, icon_max, GradeColor(row.grade), 8 * s, 0, 1.5f * s);
    }

    const float text_x = icon_max.x + 14 * s;
    const float right = end.x - 14 * s;
    draw->PushClipRect(origin, end, true);
    const char* grade = Tr(trophies::GradeName(row.grade));
    const ImVec2 grade_size = fonts.semibold->CalcTextSizeA(help, FLT_MAX, 0, grade);
    draw->AddText(fonts.semibold, help, ImVec2(right - grade_size.x, origin.y + 9 * s), GradeColor(row.grade), grade);
    draw->AddText(fonts.semibold, base, ImVec2(text_x, origin.y + 8 * s),
                  trg::Col(row.unlocked ? theme.text : theme.dim), Tr(row.name.c_str()), nullptr,
                  right - grade_size.x - 12 * s - text_x);
    draw->AddText(fonts.regular, help, ImVec2(text_x, origin.y + 26 * s), trg::Col(theme.dim),
                  Tr(row.detail.c_str()), nullptr, right - text_x);
    if (row.unlocked) {
        const std::string date = row.unlock_time > 0
                                     ? std::string(Tr("UNLOCKED")) + "  " + UnlockDate(row.unlock_time)
                                     : std::string(Tr("UNLOCKED"));
        draw->AddText(fonts.semibold, 12 * s, ImVec2(text_x, end.y - 19 * s), trg::Col(theme.accent), date.c_str());
    }
    draw->PopClipRect();
}

} // namespace dcp

namespace dcp {

void TrophyPage::DrawNotifications(trg::Ui& ui) {
    namespace notice = trophies::notice;
    if (!ui.Section("Trophy Notifications", false)) {
        return;
    }
    ui.Toggle("Trophy Notifications",
              "Shows a notification with the trophy's icon, name and grade while you play, when you earn one.",
              notice::kEnabledKey, true);
    std::vector<trg::Option> positions;
    for (const notice::PositionChoice& choice : notice::kPositions) {
        positions.push_back({std::string(choice.key), std::string(choice.label)});
    }
    ui.Combo("Notification Position", "The corner or edge of the screen where trophy notifications appear.",
             notice::kPositionKey, "top_right", positions);
    ui.SliderInt("Notification Duration", "How long each notification stays on screen, including its animation.",
                 notice::kDurationKey, 5, notice::kMinDurationSeconds, notice::kMaxDurationSeconds, "%d s");
    std::vector<trg::Option> sizes;
    for (const int size : notice::kSizes) {
        sizes.push_back({std::to_string(size), std::to_string(size) + "%"});
    }
    ui.Choice("Notification Size", "The size of trophy notifications.", notice::kSizeKey, "100", sizes, 4);
    ui.Toggle("Notification Sound", "Plays a short chime when a trophy notification appears.", notice::kSoundKey, true);
    ImGui::BeginDisabled(!ui.settings().GetBool(notice::kSoundKey, true));
    ui.SliderInt("Notification Volume", "The chime's volume, separate from the game's own volume.", notice::kVolumeKey,
                 70, 0, 100, "%d%%", notice::kVolumeStep);
    ImGui::EndDisabled();
    ui.Row("Preview Notification",
           "Shows a sample notification and its sound here. Nothing is unlocked or saved, and trophy progress is never read.");
    for (int i = 0; i < 4; ++i) {
        if (i > 0) {
            ImGui::SameLine();
        }
        if (ImGui::Button(Tr(notice::GradeLabel(notice::kSampleGrades[i])))) {
            StartPreview(i);
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(Tr("All Four"))) {
        StartPreview(4);
    }
    if (ui.ConfirmRow("Restore Defaults", "Puts the trophy notification settings back to their defaults.",
                      "Restore Defaults", "Put the trophy notification settings back to their defaults?", "Restore")) {
        for (const notice::DefaultValue& setting : notice::kDefaults) {
            ui.settings().Set(setting.key, std::string(setting.value));
        }
        ui.SetStatus("Trophy notification settings restored.");
    }
    ui.EndRows();
    ui.Spacer(6);
}

void TrophyPage::StartPreview(int which) {
    namespace notice = trophies::notice;
    std::string icon;
    if (content_ && !content_->np_comm_id.empty()) {
        icon = Utf8(trophies::TrophyDirectory(user_dir_, content_->np_comm_id) / "Icons" / "ICON0.PNG");
    }
    for (int i = 0; i < 4; ++i) {
        if (which == i || which == 4) {
            preview_.Push(notice::SampleNotice(notice::kSampleGrades[i], icon));
        }
    }
}

void TrophyPage::DrawPreview(trg::Ui& ui) {
    namespace notice = trophies::notice;
    if (!preview_.Busy()) {
        return;
    }
    notice::Settings settings = NoticeSettings(ui.settings());
    settings.enabled = true;
    const notice::Queue::Step step = preview_.Advance(NowMs(), settings);
    if (!step.notice) {
        return;
    }
    if (step.started) {
        preview_icon_ = step.notice->icon.empty() ? ImTextureID{} : Texture(PathFromUtf8(step.notice->icon));
        if (settings.sound) {
            if (!sound_) {
                sound_ = std::make_unique<notice::SoundPlayer>(true);
                sound_->SetCustomFile(Utf8(user_dir_ / notice::kCustomSoundFile));
            }
            sound_->Play(notice::VolumeGain(settings));
        }
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const notice::Rect area{viewport->Pos.x, viewport->Pos.y, viewport->Pos.x + viewport->Size.x,
                            viewport->Pos.y + viewport->Size.y};
    notice::Notice shown = *step.notice;
    shown.name = Tr(shown.name);
    const char* grade = notice::GradeLabel(shown.grade);
    ImFont* font = ui.fonts().semibold;
    const notice::Card card =
        notice::PrepareCard(font, area, settings, shown, Tr(notice::kEarnedText), *grade ? Tr(grade) : "");
    const ImTextureRef texture(preview_icon_);
    notice::DrawCard(ImGui::GetForegroundDrawList(), font, card, step.frame,
                     preview_icon_ != ImTextureID{} ? &texture : nullptr);
}

} // namespace dcp
