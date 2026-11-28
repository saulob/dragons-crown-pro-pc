// SPDX-License-Identifier: GPL-2.0-or-later
#include "dcp_trophy_overlay.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <system_error>

#include "dcp_png.h"
#include "dcp_settings.h"
#include "imgui.h"
#include "imgui_internal.h" // RegisterUserTexture
#include "localization/ui_text.h"
#include "trophies/trophy_notice_draw.h"
#include "trophies/trophy_runtime.h"
#include "trophies/trophy_sound.h"

namespace DcpTrophyOverlay {

namespace {

namespace notice = dcp::trophies::notice;

constexpr int kMaxIconSide = 1024;

// Present thread only.
notice::Queue queue;
notice::Notice current;
notice::Frame frame;
bool has_current = false;
uint64_t serial = 0;
DcpPng::Image pending_icon;
bool icon_pending = false;
ImTextureData* icon = nullptr;
std::vector<ImTextureData*> retired;

struct CardKey {
    uint64_t serial = 0;
    float width = 0, height = 0;
    int position = -1, size = 0;
    std::vector<notice::Rect> avoid;

    bool operator==(const CardKey& o) const {
        if (serial != o.serial || width != o.width || height != o.height || position != o.position || size != o.size ||
            avoid.size() != o.avoid.size()) {
            return false;
        }
        for (size_t i = 0; i < avoid.size(); ++i) {
            const notice::Rect &a = avoid[i], &b = o.avoid[i];
            if (a.x0 != b.x0 || a.y0 != b.y0 || a.x1 != b.x1 || a.y1 != b.y1) {
                return false;
            }
        }
        return true;
    }
};
CardKey card_key;
notice::Card card;

std::atomic<bool> visible{false};
std::mutex test_mutex;
std::vector<int> tests;

int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Lives as long as the process, like the game's own audio streams: no SDL call may run from a static destructor.
notice::SoundPlayer& Player() {
    static notice::SoundPlayer* player = [] {
        auto* created = new notice::SoundPlayer(false);
        const std::string folder = DcpSettings::UserFolder();
        created->SetCustomFile((folder.empty() ? std::string() : folder + "/") + notice::kCustomSoundFile);
        return created;
    }();
    return *player;
}

bool ReadIconImage(const std::string& path, DcpPng::Image& out) {
    out = {};
    if (path.empty()) {
        return false;
    }
    const std::filesystem::path file = notice::PathOfUtf8(path);
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(file, ec);
    if (ec || size == 0 || size > notice::kMaxIconBytes) {
        return false;
    }
    std::ifstream in(file, std::ios::binary);
    const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!DcpPng::DecodeRgba(bytes.data(), bytes.size(), out) || out.width > kMaxIconSide || out.height > kMaxIconSide) {
        out = {};
        return false;
    }
    return true;
}

std::string GameIcon() {
    char path[1024];
    return trophy_runtime_game_icon(path, sizeof(path)) ? std::string(path) : std::string();
}

void TakeRuntimeNotices(const notice::Settings& settings) {
    TrophyRuntimeNotice raw;
    while (trophy_runtime_take_notice(&raw)) {
        if (!settings.enabled) {
            continue;
        }
        notice::Notice item;
        item.id = raw.id;
        item.grade = raw.grade >= 1 && raw.grade <= 4 ? dcp::trophies::Grade(raw.grade) : dcp::trophies::Grade::kUnknown;
        item.name = raw.grade >= 1 && raw.grade <= 4 ? raw.name : "";
        item.np_comm_id = raw.np_comm_id;
        item.icon = raw.icon;
        queue.Push(std::move(item));
    }
}

void TakeTests(const notice::Settings& settings) {
    std::vector<int> requested;
    {
        std::scoped_lock lock{test_mutex};
        requested.swap(tests);
    }
    if (requested.empty() || !settings.enabled) {
        return;
    }
    const std::string game_icon = GameIcon();
    for (const int which : requested) {
        for (int i = 0; i < 4; ++i) {
            if (which == i || which == 4) {
                queue.Push(notice::SampleNotice(notice::kSampleGrades[i], game_icon));
            }
        }
    }
}

void Retire(ImTextureData*& texture) {
    if (texture) {
        texture->WantDestroyNextFrame = true;
        retired.push_back(texture);
        texture = nullptr;
    }
}

} // namespace

void Poll() {
    const notice::Settings settings = DcpSettings::TrophyNotice(DcpSettings::Get());
    TakeRuntimeNotices(settings);
    TakeTests(settings);
    const notice::Queue::Step step = queue.Advance(NowMs(), settings);
    if (step.started) {
        current = *step.notice;
        ++serial;
        icon_pending = true;
        ReadIconImage(current.icon, pending_icon);
        if (settings.sound) {
            Player().Play(notice::VolumeGain(settings));
        }
    }
    has_current = step.notice != nullptr;
    frame = step.frame;
    visible = has_current || icon_pending || icon || !retired.empty();
}

void PrepareTextures() {
    if (icon_pending) {
        Retire(icon);
        if (!pending_icon.rgba.empty()) {
            icon = IM_NEW(ImTextureData)();
            icon->Create(ImTextureFormat_RGBA32, pending_icon.width, pending_icon.height);
            std::memcpy(icon->GetPixels(), pending_icon.rgba.data(), pending_icon.rgba.size());
            ImGui::RegisterUserTexture(icon);
        }
        pending_icon = {};
        icon_pending = false;
    }
    if (!has_current) {
        Retire(icon);
    }
    std::erase_if(retired, [](ImTextureData* texture) {
        if (texture->Status != ImTextureStatus_Destroyed) {
            return false;
        }
        ImGui::UnregisterUserTexture(texture);
        IM_DELETE(texture);
        return true;
    });
}

void Draw(float display_width, float display_height, const std::vector<notice::Rect>& avoid) {
    if (!has_current) {
        return;
    }
    const notice::Settings settings = DcpSettings::TrophyNotice(DcpSettings::Get());
    CardKey key{serial, display_width, display_height, int(settings.position), settings.size_percent, avoid};
    if (!(key == card_key)) {
        notice::Notice shown = current;
        if (shown.synthetic) {
            shown.name = dcp::Tr(shown.name);
        }
        const char* grade = notice::GradeLabel(shown.grade);
        card = notice::PrepareCard(ImGui::GetFont(), notice::Rect{0, 0, display_width, display_height}, settings, shown,
                                   dcp::Tr(notice::kEarnedText), *grade ? dcp::Tr(grade) : "", avoid);
        card_key = std::move(key);
    }
    const ImTextureRef texture = icon ? icon->GetTexRef() : ImTextureRef();
    notice::DrawCard(ImGui::GetForegroundDrawList(), ImGui::GetFont(), card, frame, icon ? &texture : nullptr);
}

bool Visible() {
    return visible.load(std::memory_order_relaxed);
}

bool RequestTest(int which) {
    if (!DcpSettings::Get().trophy_notifications || which < 0 || which > 4) {
        return false;
    }
    std::scoped_lock lock{test_mutex};
    if (tests.size() < 8) {
        tests.push_back(which);
    }
    return true;
}

} // namespace DcpTrophyOverlay
