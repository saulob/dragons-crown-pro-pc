#include "trophies/trophy_runtime.h"

#include <cstring>
#include <string>

#include "trophies/trophy_service.h"
#include "utf8.h"

namespace {

dcp::trophies::TrophyService& Service() {
    static dcp::trophies::TrophyService service;
    return service;
}

void CopyNotice(const dcp::trophies::UnlockNotice &notice, TrophyRuntimeNotice *out) {
    const auto copy = [](char *to, size_t size, const std::string &text) {
        const size_t length = text.size() < size ? text.size() : 0;
        std::memcpy(to, text.data(), length);
        to[length] = '\0';
    };
    out->id = notice.id;
    out->grade = static_cast<int32_t>(notice.grade);
    copy(out->name, sizeof(out->name), notice.name);
    copy(out->np_comm_id, sizeof(out->np_comm_id), notice.np_comm_id);
    copy(out->icon, sizeof(out->icon), notice.icon.empty() ? std::string() : dcp::Utf8(notice.icon));
}

} // namespace

extern "C" {

void trophy_runtime_configure(const char *app0, const char *user_dir) {
    Service().Configure(dcp::PathFromUtf8(app0 ? app0 : ""), dcp::PathFromUtf8(user_dir ? user_dir : "user"));
}

int32_t trophy_runtime_create_context(int32_t *context, int32_t user, uint32_t label, uint64_t options) {
    return Service().CreateContext(context, user, label, options);
}

int32_t trophy_runtime_create_handle(int32_t *handle) {
    return Service().CreateHandle(handle);
}

int32_t trophy_runtime_register_context(int32_t context, int32_t handle, uint64_t options) {
    return Service().RegisterContext(context, handle, options);
}

int32_t trophy_runtime_destroy_handle(int32_t handle) {
    return Service().DestroyHandle(handle);
}

int32_t trophy_runtime_destroy_context(int32_t context) {
    return Service().DestroyContext(context);
}

int32_t trophy_runtime_unlock(int32_t context, int32_t handle, int32_t trophy_id, int32_t *platinum_id) {
    return Service().UnlockTrophy(context, handle, trophy_id, platinum_id);
}

void trophy_runtime_set_unlock_listener(void (*listener)(const char *np_comm_id, int32_t id, int32_t grade)) {
    if (!listener) {
        Service().SetUnlockListener(nullptr);
        return;
    }
    Service().SetUnlockListener([listener](const std::string &np, int id, dcp::trophies::Grade grade) {
        listener(np.c_str(), id, static_cast<int32_t>(grade));
    });
}

int trophy_runtime_set_info(char *np_comm_id, int size, int32_t *trophies) {
    const std::string np = Service().NpCommId();
    if (np.empty() || !np_comm_id || size <= 0 || int(np.size()) >= size) return 0;
    std::memcpy(np_comm_id, np.c_str(), np.size() + 1);
    if (trophies) *trophies = Service().TrophyCount();
    return 1;
}

int32_t trophy_runtime_game_info(int32_t context, int32_t handle, void *details, void *data) {
    return Service().GetGameInfo(context, handle, details, data);
}

int32_t trophy_runtime_trophy_info(int32_t context, int32_t handle, int32_t trophy_id, void *details, void *data) {
    return Service().GetTrophyInfo(context, handle, trophy_id, details, data);
}

int32_t trophy_runtime_unlock_state(int32_t context, int32_t handle, uint32_t *flags, uint32_t *count) {
    return Service().GetUnlockState(context, handle, reinterpret_cast<dcp::trophies::FlagArray *>(flags), count);
}

int trophy_runtime_take_notice(TrophyRuntimeNotice *out) {
    dcp::trophies::UnlockNotice notice;
    if (!out || !Service().TakeNotice(notice)) {
        return 0;
    }
    CopyNotice(notice, out);
    return 1;
}

int trophy_runtime_game_icon(char *out, int size) {
    const std::filesystem::path icon = Service().GameIcon();
    const std::string text = icon.empty() ? std::string() : dcp::Utf8(icon);
    if (!out || size <= 0 || text.empty() || text.size() >= static_cast<size_t>(size)) {
        return 0;
    }
    std::memcpy(out, text.c_str(), text.size() + 1);
    return 1;
}

}
