#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <trg/launcher.h>

#include "game_storage.h"

namespace dcp {

// An installation waiting for the Install Game confirmation, read from its source before anything is written.
struct StorageOffer {
    std::string title, region, version, title_id;
    bool folder = false;
    bool update = false;
    bool installed = false;    // this build is already installed and ready
    bool base_missing = false; // an update without its base game
    android::storage::SpaceNeed need;
};

enum class StorageDecision { kNone, kCancel, kInstall, kReinstall };

// What the move reports while it runs; written by the move's thread, read by the frame.
struct MoveMeter {
    std::atomic<int> stage{0};
    std::atomic<uint64_t> done{0}, total{0};
};

// Game Storage on the Android launcher: the Install Game confirmation, the Play page's Game Storage section, Move Game
// Installation and the card shown while the installation's storage is absent. It draws and decides; the launcher runs
// installs and moves. Nothing here needs Android, so headless tests draw it.
class AndroidStoragePage {
public:
    using Log = std::function<void(const std::string&)>;
    // `probe` tells whether a folder takes hard links; tests replace the real probe.
    AndroidStoragePage(std::filesystem::path game_dir, Log log,
                       std::function<bool(const std::filesystem::path&)> probe = android::storage::ProbeHardLinks);
    ~AndroidStoragePage();

    void SetVolumes(std::vector<android::storage::Volume> volumes);
    // Reads the location again; `installed` tells whether any build is installed there.
    void Refresh(bool installed);
    // The activity's listing, or internal storage alone until one arrives.
    const std::vector<android::storage::Volume>& volumes() const { return volumes_.empty() ? fallback_ : volumes_; }
    const android::storage::Location& location() const { return location_; }
    bool available() const { return location_.available(); }
    std::string LocationName() const;

    // Install Game: `fixed` keeps the current location (installed builds stay together).
    void Offer(const StorageOffer& offer);
    StorageDecision InstallDialog(trg::Ui& ui, std::string& volume_id);
    bool offering() const { return offer_.has_value(); }
    void CancelOffer() { offer_.reset(); }

    // The Game Storage section; `busy` while an install or move runs.
    void Rows(trg::Ui& ui, bool busy);
    // Move Game Installation, Change Location (install again elsewhere) and old-copy removal answers, once.
    std::optional<std::string> TakeMoveRequest();
    bool TakeLocationChange();
    std::optional<std::string> TakeRetiredRemoval();
    bool TakeRetry();
    const std::vector<android::storage::RetiredCopy>& retired() const { return retired_; }

    // Play's card while the installation's storage is absent: Retry and Change Location.
    void UnavailableCard(trg::Ui& ui);
    // The move's stage, bytes, speed and time left; Cancel returns true.
    bool MoveProgress(trg::Ui& ui, const MoveMeter& meter, double now);

    // The destinations of an offer or a move, for tests.
    std::vector<android::storage::Destination> Plan(const android::storage::SpaceNeed& need, bool include_current);

private:
    struct Probe {
        bool links = false;
        android::storage::FileSystem fs = android::storage::FileSystem::kUnknown;
    };
    const Probe& ProbeOf(const android::storage::Volume& volume);
    std::filesystem::path HomeOf(const android::storage::Volume& volume) const;
    bool VolumeCard(const android::storage::Destination& destination, bool selected, float height, const char* note);
    void Destinations(std::vector<android::storage::Destination>& list, size_t& selected, float height);
    void MoveDialog(trg::Ui& ui);
    void ChangeDialog(trg::Ui& ui);
    void DefaultRow(trg::Ui& ui, bool busy);
    void RetiredRows(trg::Ui& ui, bool busy);
    void StartMeasure();

    std::filesystem::path game_dir_;
    Log log_;
    std::function<bool(const std::filesystem::path&)> probe_;
    std::vector<android::storage::Volume> volumes_, fallback_;
    const trg::Theme* theme_ = nullptr;
    const trg::Fonts* fonts_ = nullptr;
    android::storage::Location location_;
    bool installed_ = false;
    std::map<std::string, Probe> probes_;
    std::optional<StorageOffer> offer_;
    bool open_offer_ = false, open_move_ = false, open_change_ = false;
    size_t offer_choice_ = 0, move_choice_ = 0;
    std::string offer_reason_;
    std::optional<std::string> move_request_, retired_request_;
    bool change_request_ = false;
    std::vector<android::storage::RetiredCopy> retired_;
    bool retry_ = false;
    std::future<android::storage::InstallSize> measuring_;
    std::optional<android::storage::InstallSize> size_;
    double rate_ = 0.0, rate_at_ = -1.0;
    uint64_t rate_done_ = 0;
};

} // namespace dcp
