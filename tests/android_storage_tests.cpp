// Android Game Storage (android/native/game_storage.cpp) on the desktop: the volume listing, the location record and
// its states, the 2.0.0 layout, the space plan, installs that activate their location only once complete, moves
// between simulated volumes with faults, I/O errors, removed or replaced cards and interruptions at every step,
// recovery, old copies, and the folders a removal may and may not touch. Every volume is a folder in an isolated
// temporary directory. Run by dcp-android-install-tests.

#include <chrono>
#include <functional>
#include <map>
#include <set>
#include <thread>

#ifndef _WIN32
#include <csignal>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "android_install_support.h"
#include "game_storage.h"

namespace dcp {
namespace {

namespace storage = android::storage;
using storage::Volume;
using storage::VolumeKind;

constexpr char kSdId[] = "abcd-1234";
constexpr char kUsbId[] = "0123-4567";

Volume MakeVolume(std::string id, VolumeKind kind, fs::path app_dir, bool writable = true) {
    Volume volume;
    volume.id = std::move(id);
    volume.kind = kind;
    volume.app_dir = std::move(app_dir);
    volume.total = 64ull << 30;
    volume.free = 32ull << 30;
    volume.removable = kind != VolumeKind::kInternal;
    volume.writable = writable;
    return volume;
}

// Internal storage, an SD card and a USB drive, each an app folder inside the temporary directory; the player's saves
// and settings in the game folder, and files of other apps or the player beside the app folders.
struct Fixture {
    TempDir temp;
    fs::path game_dir, sd_app, usb_app;
    std::vector<Volume> volumes;
    std::map<fs::path, std::string> personal;
    std::map<fs::path, fs::path> removed; // app folder -> where its files are while its card is out

    Fixture() {
        game_dir = temp.path / "data" / "files" / "game";
        sd_app = temp.path / "storage" / "ABCD-1234" / "Android" / "data" / "app" / "files";
        usb_app = temp.path / "storage" / "0123-4567" / "Android" / "data" / "app" / "files";
        for (const fs::path& dir : {game_dir, sd_app, usb_app}) fs::create_directories(dir);
        volumes = {MakeVolume(storage::kInternalId, VolumeKind::kInternal, game_dir.parent_path()),
                   MakeVolume(kSdId, VolumeKind::kSdCard, sd_app), MakeVolume(kUsbId, VolumeKind::kUsb, usb_app)};
        personal = {{game_dir / "user" / "dcp.ini", "language=en\n"},
                    {game_dir / "user" / "savedata" / "SAVE0.DAT", std::string(4096, '\x5a')},
                    {game_dir / "user" / "integrity" / "lineage.bin", "lineage"},
                    {game_dir / "user" / "combat_records.json", "{}"},
                    {sd_app / "personal.txt", "not the game's"},
                    {sd_app.parent_path().parent_path() / "other.app" / "files" / "data.bin", "other app"},
                    {sd_app / "game-notmanaged" / "keep.txt", "unmanaged folder"}};
        for (const auto& [path, content] : personal) WriteAll(path, content);
    }

    const Volume& Vol(std::string_view id) const { return *storage::FindVolume(volumes, id); }

    void Remove(const fs::path& app_dir) {
        std::error_code ec;
        fs::rename(app_dir, app_dir.parent_path() / "away", ec);
        CHECK(!ec);
        removed[app_dir] = app_dir.parent_path() / "away";
    }

    void Insert(const fs::path& app_dir) {
        std::error_code ec;
        fs::rename(removed.at(app_dir), app_dir, ec);
        CHECK(!ec);
        removed.erase(app_dir);
    }

    // Where a file of this fixture is now.
    fs::path At(const fs::path& path) const {
        for (const auto& [app_dir, away] : removed) {
            const fs::path relative = path.lexically_relative(app_dir);
            if (!relative.empty() && *relative.begin() != "..") return away / relative;
        }
        return path;
    }

    bool PersonalIntact() const {
        for (const auto& [path, content] : personal) {
            if (ReadAll(At(path)) != content) {
                std::printf("  changed: %s\n", Utf8(path.lexically_relative(temp.path)).c_str());
                return false;
            }
        }
        return true;
    }

    storage::Location Where() const { return storage::Resolve(game_dir, &volumes); }

    // A folder the move left in a volume's app folder (staging or an unrecorded root).
    bool MoveResidue(const fs::path& home) const {
        std::error_code ec;
        const storage::Location location = Where();
        for (const fs::directory_entry& entry : fs::directory_iterator(home, ec)) {
            const std::string name = Utf8(entry.path().filename());
            if (name.starts_with(storage::kStagingPrefix)) return true;
            if (name.starts_with(storage::kRootPrefix) && name != "game-notmanaged" &&
                !(location.available() && entry.path() == location.record.root)) {
                return true;
            }
        }
        return false;
    }
};

bool LegacyRemoved(const fs::path& game_dir) {
    std::error_code ec;
    return !fs::exists(game_dir / "prepared", ec) && !fs::exists(game_dir / "image", ec);
}

struct Mover {
    std::string fault_step;
    storage::Fault fault = storage::Fault::kNone;
    std::function<void()> at_fault; // what happens to the volumes at that step (a card removed or swapped)
    std::function<bool(storage::MoveStage, uint64_t, uint64_t)> progress;
    std::vector<std::string> lines;

    storage::MoveResult Run(const Fixture& fx, std::string_view to, std::span<const GameBuild> builds) {
        storage::MoveObserver observer;
        observer.log = [this](const std::string& line) { lines.push_back(line); };
        observer.progress = progress;
        bool fired = false;
        observer.fault = [&](std::string_view step) {
            if (fired || fault_step.empty() || !step.starts_with(fault_step)) return storage::Fault::kNone;
            fired = true;
            if (at_fault) at_fault();
            return fault;
        };
        return storage::MoveInstallation(fx.game_dir, fx.volumes, fx.Vol(to), observer, builds);
    }

    // Log lines name volumes as <sd-card abcd...>, never by a full id or a path.
    bool Private(const Fixture& fx) const {
        for (const std::string& line : lines) {
            if (Contains(line, Utf8(fx.temp.path)) || Contains(line, kSdId) || Contains(line, kUsbId)) return false;
        }
        return true;
    }
};

// Android's paths made absolute on the host running the test.
std::string HostPath(std::string_view android_path) {
    return Utf8(fs::temp_directory_path().root_path()) + std::string(android_path);
}

void TestVolumes() {
    const std::string text = "volume\tinternal\tinternal\t0\t1\t100\t50\t" + HostPath("data/user/0/app/files") + "\t\n" +
                             "volume\tABCD-1234\tsd\t1\t1\t200\t150\t" + HostPath("storage/ABCD-1234/files") + "\tSD card\r\n" +
                             "volume\tabcd-1234\tusb\t1\t1\t1\t1\t" + HostPath("storage/x") + "\tduplicate id\n" +
                             "volume\tinternal\tsd\t1\t1\t1\t1\t" + HostPath("storage/y") + "\tinternal id with another kind\n" +
                             "volume\t0123-4567\tusb\t1\t0\t300\t10\trelative/path\tnot absolute\n" +
                             "volume\t9999-0000\tother\t0\t0\t300\t10\t" + HostPath("mnt/expand/x") + "\n" +
                             "garbage line\n";
    const std::vector<Volume> volumes = storage::ParseVolumes(text);
    CHECK(volumes.size() == 2);
    if (volumes.size() != 2) return;
    CHECK(volumes[0].id == storage::kInternalId && volumes[0].kind == VolumeKind::kInternal && volumes[0].free == 50);
    CHECK(volumes[1].id == kSdId && volumes[1].kind == VolumeKind::kSdCard && volumes[1].removable &&
          volumes[1].writable && volumes[1].total == 200 && volumes[1].label == "SD card");
    CHECK(storage::FindVolume(volumes, kSdId) == &volumes[1]);
    CHECK(storage::FindVolume(volumes, "ffff-0000") == nullptr);
    CHECK(storage::LogName(VolumeKind::kSdCard, kSdId) == "<sd-card abcd...>");
    CHECK(storage::LogName(VolumeKind::kInternal, storage::kInternalId) == "<internal-storage>");
    CHECK(storage::ParseVolumes("").empty());
}

void TestRecords() {
    storage::Record record;
    record.volume = kSdId;
    record.kind = VolumeKind::kSdCard;
    record.label = "SD card";
    record.storage_id = storage::NewStorageId();
    CHECK(storage::ValidStorageId(record.storage_id));
    CHECK(storage::NewStorageId() != record.storage_id);
    record.root = storage::ExternalRoot(fs::path(HostPath("storage/ABCD-1234/files")), record.storage_id);
    const std::optional<storage::Record> parsed = storage::ParseRecord(storage::FormatRecord(record));
    CHECK(parsed && parsed->volume == record.volume && parsed->kind == record.kind && parsed->root == record.root &&
          parsed->storage_id == record.storage_id);

    storage::Record wrong = record;
    wrong.root = HostPath("storage/ABCD-1234/files/game-000000000000");
    CHECK(!storage::ParseRecord(storage::FormatRecord(wrong)));
    wrong = record;
    wrong.root = "relative/game-" + record.storage_id.substr(0, 12);
    CHECK(!storage::ParseRecord(storage::FormatRecord(wrong)));
    wrong = record;
    wrong.kind = VolumeKind::kInternal;
    CHECK(!storage::ParseRecord(storage::FormatRecord(wrong)));
    CHECK(!storage::ParseRecord("format=2\nvolume=internal\nkind=internal\n"));
    CHECK(!storage::ParseRecord(""));
}

void TestLegacyAndStates(const SyntheticBuilds& sb) {
    Fixture fx;
    sb.Install(fx.game_dir, kUs100);
    storage::Location legacy = fx.Where();
    CHECK(legacy.legacy && legacy.available() && legacy.record.root == fx.game_dir);
    CHECK(storage::RootsFor(legacy).prepared == fx.game_dir / "prepared");

    // A 2.0.0 installation is registered where it is, once, and nothing moves.
    std::string error;
    CHECK(storage::EnsureRecord(fx.game_dir, error));
    const std::string first = ReadAll(fx.game_dir / storage::kRecordFile);
    CHECK(storage::EnsureRecord(fx.game_dir, error));
    CHECK(ReadAll(fx.game_dir / storage::kRecordFile) == first);
    const storage::Location registered = fx.Where();
    CHECK(registered.available() && !registered.legacy && registered.record.internal() &&
          registered.record.root == fx.game_dir);
    CHECK(sb.Valid(fx.game_dir, kUs100));
    CHECK(fx.PersonalIntact());

    // An unreadable record falls back to the internal installation that exists; without one it is invalid.
    WriteAll(fx.game_dir / storage::kRecordFile, "format=1\nvolume=\n");
    CHECK(fx.Where().available() && fx.Where().record.root == fx.game_dir);
    Fixture empty;
    WriteAll(empty.game_dir / storage::kRecordFile, "nonsense");
    CHECK(empty.Where().state == storage::State::kInvalid);
}

// Installs to `volume` as the launcher does: a target, the files, the commit.
bool InstallTo(const Fixture& fx, const SyntheticBuilds& sb, std::string_view volume, size_t build) {
    std::string error;
    const std::optional<storage::InstallTarget> target =
        storage::BeginInstall(fx.game_dir, fx.volumes, fx.Vol(volume), error, sb.builds);
    if (!target) return false;
    sb.InstallAt(storage::RootsFor(target->location), build);
    return storage::CommitInstall(fx.game_dir, fx.volumes, error, sb.builds);
}

std::string RecordText(const Fixture& fx) { return ReadAll(fx.game_dir / storage::kRecordFile); }

bool HasRetired(const Fixture& fx, std::string_view volume) {
    for (const storage::Record& record : storage::ReadRetired(fx.game_dir)) {
        if (record.volume == volume) return true;
    }
    return false;
}

void Rename(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    fs::rename(from, to, ec);
    CHECK(!ec);
}

// The location is only a target until the installation there is complete and validated: the record is written once,
// at the commit, and never by choosing.
void TestInstallTargetAndDefaults(const SyntheticBuilds& sb) {
    Fixture fx;
    std::string error;
    std::optional<storage::InstallTarget> target =
        storage::BeginInstall(fx.game_dir, fx.volumes, fx.Vol(kSdId), error, sb.builds);
    CHECK(target && target->pending && storage::InstallPending(fx.game_dir));
    if (!target) return;
    const fs::path sd_root = target->location.record.root;
    CHECK(sd_root.parent_path() == fx.sd_app && fs::is_regular_file(sd_root / storage::kMarkerFile));
    CHECK(!fs::exists(fx.game_dir / storage::kRecordFile) && fx.Where().legacy && fx.Where().record.internal());
    // Nothing installed yet: the commit is refused and the record stays as it was.
    CHECK(!storage::CommitInstall(fx.game_dir, fx.volumes, error, sb.builds) && Contains(error, "readiness"));
    CHECK(!fs::exists(fx.game_dir / storage::kRecordFile));
    sb.InstallAt(storage::RootsFor(target->location), kUs100);
    CHECK(storage::CommitInstall(fx.game_dir, fx.volumes, error, sb.builds));
    CHECK(!storage::InstallPending(fx.game_dir) && fx.Where().record.volume == kSdId && fx.Where().record.root == sd_root);
    CHECK(android::RootsOf(fx.game_dir).prepared == sd_root / "prepared");

    // Installed builds stay together; the active location takes more installs in place; read-only is refused.
    CHECK(!storage::BeginInstall(fx.game_dir, fx.volumes, fx.Vol(storage::kInternalId), error, sb.builds));
    CHECK(Contains(error, "move") && !storage::InstallPending(fx.game_dir));
    target = storage::BeginInstall(fx.game_dir, fx.volumes, fx.Vol(kSdId), error, sb.builds);
    CHECK(target && !target->pending && target->location.record.root == sd_root && !storage::InstallPending(fx.game_dir));
    Volume read_only = fx.Vol(kUsbId);
    read_only.writable = false;
    CHECK(!storage::BeginInstall(fx.game_dir, fx.volumes, read_only, error, sb.builds));
    CHECK(fx.Where().record.volume == kSdId && fx.PersonalIntact());

    CHECK(storage::ReadDefault(fx.game_dir) == storage::kAskEveryTime);
    CHECK(storage::WriteDefault(fx.game_dir, kUsbId, error));
    CHECK(storage::ReadDefault(fx.game_dir) == kUsbId);
    CHECK(!storage::WriteDefault(fx.game_dir, "bad\nvalue", error));
    CHECK(!storage::WriteDefault(fx.game_dir, "", error));
    CHECK(storage::ReadDefault(fx.game_dir) == kUsbId);
    // The preference never changes where the game is installed.
    CHECK(fx.Where().record.volume == kSdId);
}

// A cancelled or failed install (the real installer), a killed process and a card removed before activation: the
// previous installation stays the active one, untouched.
void TestInstallFailureKeepsLocation(const SyntheticBuilds& sb) {
    Fixture fx;
    CHECK(InstallTo(fx, sb, kUsbId, kJp103));
    const storage::Location usb = fx.Where();
    const std::string record = RecordText(fx);
    const fs::path folder = fx.temp.path / "source" / "CUSA10454";
    sb.WriteGame(folder, kUs100);
    // The USB drive is removed; installing on the SD card is cancelled, then fails (a synthetic executable cannot be
    // prepared), both before activation.
    Rename(fx.usb_app, fx.usb_app.parent_path() / "away");
    std::string error;
    for (const bool cancel : {true, false}) {
        const std::optional<storage::InstallTarget> target =
            storage::BeginInstall(fx.game_dir, fx.volumes, fx.Vol(kSdId), error, sb.builds);
        CHECK(target && target->pending);
        if (!target) return;
        InstallHooks hooks;
        hooks.progress = [cancel](uint64_t, uint64_t) { return !cancel; };
        const InstallResult result = InstallGame(folder, storage::RootsFor(target->location), hooks, sb.builds);
        CHECK(!result.ok() && (result.status == InstallStatus::kCancelled) == cancel);
        storage::AbortInstall(fx.game_dir, fx.volumes, {}, sb.builds);
        CHECK(!storage::InstallPending(fx.game_dir) && !fs::exists(target->location.record.root));
        CHECK(RecordText(fx) == record && !fx.MoveResidue(fx.sd_app));
    }
    Rename(fx.usb_app.parent_path() / "away", fx.usb_app);
    CHECK(fx.Where().available() && fx.Where().record.root == usb.record.root && sb.ValidAt(storage::RootsFor(usb), kJp103));
    CHECK(ReadAll(folder / "sce_sys" / "param.sfo") == LayerSfo(sb.builds[kUs100], FinishedLayer(sb.builds[kUs100]), "gd"));

    // Killed before activation with half the files: rolled back at the next start.
    Rename(fx.usb_app, fx.usb_app.parent_path() / "away");
    std::optional<storage::InstallTarget> target =
        storage::BeginInstall(fx.game_dir, fx.volumes, fx.Vol(kSdId), error, sb.builds);
    CHECK(target.has_value());
    if (!target) return;
    WriteAll(target->location.record.root / "prepared" / ".install-CUSA10454" / "eboot.bin", "partial");
    storage::Refresh(fx.game_dir, fx.volumes, {}, sb.builds);
    CHECK(!storage::InstallPending(fx.game_dir) && !fs::exists(target->location.record.root) && RecordText(fx) == record);

    // The card holding the target is removed before activation: the commit is refused, the record stays, and the
    // target's folder is listed as an old copy until the card is back, then removed only on request.
    target = storage::BeginInstall(fx.game_dir, fx.volumes, fx.Vol(kSdId), error, sb.builds);
    CHECK(target.has_value());
    if (!target) return;
    sb.InstallAt(storage::RootsFor(target->location), kUs100);
    const fs::path sd_target = target->location.record.root;
    Rename(fx.sd_app, fx.sd_app.parent_path() / "away");
    CHECK(!storage::CommitInstall(fx.game_dir, fx.volumes, error, sb.builds));
    storage::AbortInstall(fx.game_dir, fx.volumes, {}, sb.builds);
    CHECK(!storage::InstallPending(fx.game_dir) && RecordText(fx) == record && HasRetired(fx, kSdId));
    Rename(fx.sd_app.parent_path() / "away", fx.sd_app);
    Rename(fx.usb_app.parent_path() / "away", fx.usb_app);
    const std::vector<storage::RetiredCopy> copies = storage::RetiredCopies(fx.game_dir, fx.volumes);
    CHECK(copies.size() == 1 && copies[0].present && copies[0].root == sd_target && fs::exists(sd_target));
    CHECK(!storage::RemoveRetired(fx.game_dir, fx.volumes, usb.record.storage_id, error));
    CHECK(copies.size() == 1 && storage::RemoveRetired(fx.game_dir, fx.volumes, copies[0].record.storage_id, error));
    CHECK(!fs::exists(sd_target) && storage::ReadRetired(fx.game_dir).empty());
    CHECK(sb.ValidAt(storage::RootsFor(fx.Where()), kJp103) && fx.PersonalIntact());
}

// Change Location while the card is absent: an explicit reinstall elsewhere. Nothing is promised from the card, nothing
// on it is deleted, and the saves stay readable throughout.
void TestReinstallWhileCardAbsent(const SyntheticBuilds& sb) {
    Fixture fx;
    CHECK(InstallTo(fx, sb, kSdId, kUs100));
    const storage::Location sd = fx.Where();
    fx.Remove(fx.sd_app);
    CHECK(fx.Where().state == storage::State::kMissing && fx.PersonalIntact());
    CHECK(InstallTo(fx, sb, storage::kInternalId, kJp103));
    CHECK(fx.Where().available() && fx.Where().record.internal() && sb.Valid(fx.game_dir, kJp103));
    CHECK(HasRetired(fx, kSdId) && fx.PersonalIntact() && !fs::exists(fx.sd_app)); // nothing recreates the absent card
    std::vector<storage::RetiredCopy> copies = storage::RetiredCopies(fx.game_dir, fx.volumes);
    CHECK(copies.size() == 1 && !copies[0].present);
    std::string error;
    CHECK(copies.size() == 1 && !storage::RemoveRetired(fx.game_dir, fx.volumes, copies[0].record.storage_id, error));

    // The card is back: its installation is intact and listed, and goes only when the player removes it.
    fx.Insert(fx.sd_app);
    storage::Refresh(fx.game_dir, fx.volumes, {}, sb.builds);
    copies = storage::RetiredCopies(fx.game_dir, fx.volumes);
    CHECK(copies.size() == 1 && copies[0].present && sb.ValidAt(storage::RootsFor(sd), kUs100));
    // A swapped folder with another identity is not the old copy and is never removed.
    WriteAll(sd.record.root / storage::kMarkerFile, "storage_id=" + storage::NewStorageId() + "\n");
    CHECK(!storage::RemoveRetired(fx.game_dir, fx.volumes, sd.record.storage_id, error));
    CHECK(sb.ValidAt(storage::RootsFor(sd), kUs100));
    storage::RetiredCopies(fx.game_dir, fx.volumes); // pruned: no longer ours
    CHECK(storage::ReadRetired(fx.game_dir).empty() && fs::exists(sd.record.root) && fx.PersonalIntact());

    // Killed after the installer finished but before the commit: the complete installation is activated at the next
    // start, and the absent card's copy is listed, not dropped.
    Fixture killed;
    CHECK(InstallTo(killed, sb, kSdId, kUs100));
    killed.Remove(killed.sd_app);
    const std::optional<storage::InstallTarget> target =
        storage::BeginInstall(killed.game_dir, killed.volumes, killed.Vol(kUsbId), error, sb.builds);
    CHECK(target.has_value());
    if (!target) return;
    sb.InstallAt(storage::RootsFor(target->location), kJp103);
    const storage::Location after = storage::Refresh(killed.game_dir, killed.volumes, {}, sb.builds);
    CHECK(!storage::InstallPending(killed.game_dir) && after.record.volume == kUsbId && HasRetired(killed, kSdId));
    CHECK(killed.PersonalIntact() && !fs::exists(killed.sd_app));
    killed.Insert(killed.sd_app);
    CHECK(killed.PersonalIntact());
}

void TestCardIdentity(const SyntheticBuilds& sb) {
    Fixture fx;
    CHECK(InstallTo(fx, sb, kSdId, kUs100));
    const fs::path root = fx.Where().record.root;

    // The same card mounted at a new place: the installation is found there and the record follows it.
    const fs::path moved_app = fx.temp.path / "storage" / "media_rw" / "ABCD-1234" / "files";
    fs::create_directories(moved_app.parent_path());
    std::error_code ec;
    fs::rename(fx.sd_app, moved_app, ec);
    CHECK(!ec);
    std::vector<Volume> remounted = {fx.Vol(storage::kInternalId), MakeVolume(kSdId, VolumeKind::kSdCard, moved_app)};
    const storage::Location found = storage::Refresh(fx.game_dir, remounted, {}, sb.builds);
    CHECK(found.available() && found.record.root == moved_app / root.filename());
    const std::optional<storage::Record> stored = storage::ReadRecord(fx.game_dir);
    CHECK(stored && stored->root == moved_app / root.filename());
    CHECK(sb.ValidAt(storage::RootsFor(found), kUs100));

    // Another card with the same folder name but another identity is not trusted, and nothing on it is touched.
    WriteAll(moved_app / root.filename() / storage::kMarkerFile, "storage_id=" + storage::NewStorageId() + "\n");
    const storage::Location other = storage::Resolve(fx.game_dir, &remounted);
    CHECK(other.state == storage::State::kMismatch && !other.available());
    CHECK(fs::is_regular_file(moved_app / root.filename() / "prepared" / sb.builds[kUs100].folder / "eboot.bin"));

    // No card at all: missing, never an empty installation in internal storage.
    const std::vector<Volume> internal_only = {fx.Vol(storage::kInternalId)};
    const storage::Location absent = storage::Resolve(fx.game_dir, &internal_only);
    CHECK(absent.state == storage::State::kMissing);
    CHECK(!fs::exists(fx.game_dir / "prepared"));
}

void TestSpacePlan() {
    using storage::SourceKind;
    storage::SpaceNeed package{10ull << 30, 5ull << 30, 0, SourceKind::kPackage};
    CHECK(storage::RequiredBytes(package, true) == (10ull << 30) + storage::kInstallMargin);
    CHECK(storage::RequiredBytes(package, false) == (10ull << 30) + storage::kInstallMargin);
    storage::SpaceNeed folder{10ull << 30, 1ull << 30, 0, SourceKind::kFolder};
    CHECK(storage::RequiredBytes(folder, true) == (10ull << 30) + storage::kInstallMargin);
    CHECK(storage::RequiredBytes(folder, false) == (20ull << 30) + storage::kInstallMargin);
    storage::SpaceNeed update{2ull << 30, 1ull << 30, 9ull << 30, SourceKind::kUpdate};
    CHECK(storage::RequiredBytes(update, true) == (2ull << 30) + storage::kInstallMargin);
    CHECK(storage::RequiredBytes(update, false) == (11ull << 30) + storage::kInstallMargin);

    Volume internal = MakeVolume(storage::kInternalId, VolumeKind::kInternal, "/data/files");
    Volume sd = MakeVolume(kSdId, VolumeKind::kSdCard, "/storage/ABCD-1234/files");
    internal.free = 4ull << 30;
    sd.free = 100ull << 30;
    const storage::Destination fat = storage::PlanDestination(sd, package, false, storage::FileSystem::kFat);
    CHECK(fat.file_too_large && !fat.usable());
    const storage::Destination exfat = storage::PlanDestination(sd, package, false, storage::FileSystem::kUnlimited);
    CHECK(!exfat.file_too_large && exfat.usable() && exfat.remaining == sd.free - exfat.required);
    const storage::Destination small = storage::PlanDestination(internal, package, true, storage::FileSystem::kUnlimited);
    CHECK(!small.usable() && small.missing == small.required - internal.free);
    storage::SpaceNeed four_gib{5ull << 30, storage::kFat32MaxFile, 0, SourceKind::kPackage};
    CHECK(!storage::PlanDestination(sd, four_gib, true, storage::FileSystem::kFat).file_too_large);

    // The first choice: a usable default, else internal storage, else the first usable volume, with the reason.
    std::vector<storage::Destination> list = {small, exfat};
    std::string reason;
    CHECK(storage::InitialChoice(list, storage::kAskEveryTime, reason) == 1);
    CHECK(Contains(reason, "Internal storage does not have enough free space") && Contains(reason, "SD Card"));
    CHECK(storage::InitialChoice(list, kSdId, reason) == 1 && reason.empty());
    CHECK(storage::InitialChoice(list, storage::kInternalId, reason) == 1);
    CHECK(Contains(reason, "Your default location") && Contains(reason, "cannot take this installation"));
    CHECK(storage::InitialChoice(list, "ffff-0000", reason) == 1);
    CHECK(Contains(reason, "not available right now"));
    internal.free = 200ull << 30;
    list = {storage::PlanDestination(internal, package, true, storage::FileSystem::kUnlimited), exfat};
    CHECK(storage::InitialChoice(list, storage::kAskEveryTime, reason) == 0 && reason.empty());
    CHECK(storage::InitialChoice(list, kSdId, reason) == 1);
    list = {small, fat};
    CHECK(storage::InitialChoice(list, storage::kAskEveryTime, reason) == 0); // nothing fits: internal, disabled

    const std::string mounts = "/dev/block/vold/public:179,1 /mnt/media_rw/ABCD-1234 vfat rw 0 0\n"
                               "/dev/fuse /storage/ABCD-1234 fuse rw 0 0\n"
                               "/dev/block/vold/public:8,1 /mnt/media_rw/0123-4567 exfat rw 0 0\n";
    CHECK(storage::FileSystemFromMounts(mounts, kSdId) == storage::FileSystem::kFat);
    CHECK(storage::FileSystemFromMounts(mounts, kUsbId) == storage::FileSystem::kUnlimited);
    CHECK(storage::FileSystemFromMounts(mounts, "ffff-0000") == storage::FileSystem::kUnknown);
    CHECK(storage::FileSystemFromMounts(mounts, storage::kInternalId) == storage::FileSystem::kUnknown);
}

void AddHardLink(const fs::path& root, const GameBuild& build) {
    std::error_code ec;
    fs::create_hard_link(root / "prepared" / build.folder / "DRACRO.CPK", root / "image" / build.folder / "linked.cpk", ec);
}

void TestMoveRoundTrip(const SyntheticBuilds& sb) {
    Fixture fx;
    sb.Install(fx.game_dir, kUs100);
    sb.Install(fx.game_dir, kJp103);
    AddHardLink(fx.game_dir, sb.builds[kUs100]);
    const storage::InstallSize before = storage::MeasureInstallation(fx.game_dir);
    CHECK(before.ok && before.files > 0 && before.bytes > 0);
#ifndef _WIN32
    CHECK(before.unique < before.bytes);
#endif

    // Internal (2.0.0 layout) to the SD card.
    Mover mover;
    std::vector<int> stages;
    mover.progress = [&](storage::MoveStage stage, uint64_t, uint64_t) {
        if (stages.empty() || stages.back() != int(stage)) stages.push_back(int(stage));
        return true;
    };
    storage::MoveResult moved = mover.Run(fx, kSdId, sb.builds);
    CHECK(moved.status == storage::MoveStatus::kMoved);
    CHECK(stages == std::vector<int>({1, 2, 3, 4, 5}));
    storage::Location at_sd = fx.Where();
    CHECK(at_sd.available() && at_sd.record.volume == kSdId && at_sd.record.root.parent_path() == fx.sd_app);
    CHECK(sb.ValidAt(storage::RootsFor(at_sd), kUs100) && sb.ValidAt(storage::RootsFor(at_sd), kJp103));
    CHECK(LegacyRemoved(fx.game_dir) && !storage::MovePending(fx.game_dir) && !fx.MoveResidue(fx.sd_app));
    CHECK(storage::MeasureInstallation(at_sd.record.root).bytes == before.bytes);
#ifndef _WIN32
    CHECK(fs::hard_link_count(at_sd.record.root / "image" / sb.builds[kUs100].folder / "linked.cpk") == 2);
#endif
    CHECK(fx.PersonalIntact() && mover.Private(fx));

    // SD card to a USB drive, then back to internal storage: no package needed, every build moves together.
    moved = Mover{}.Run(fx, kUsbId, sb.builds);
    CHECK(moved.status == storage::MoveStatus::kMoved);
    const storage::Location at_usb = fx.Where();
    CHECK(at_usb.record.volume == kUsbId && sb.ValidAt(storage::RootsFor(at_usb), kJp103));
    CHECK(!fs::exists(at_sd.record.root) && !fx.MoveResidue(fx.usb_app));
    moved = Mover{}.Run(fx, storage::kInternalId, sb.builds);
    CHECK(moved.status == storage::MoveStatus::kMoved);
    const storage::Location back = fx.Where();
    CHECK(back.record.internal() && back.record.root.parent_path() == fx.game_dir);
    CHECK(sb.ValidAt(storage::RootsFor(back), kUs100) && sb.ValidAt(storage::RootsFor(back), kJp103));
    CHECK(!fs::exists(at_usb.record.root));
    CHECK(android::RootsOf(fx.game_dir).prepared == back.record.root / "prepared");
    CHECK(fx.PersonalIntact());

    // Refused: the same location, a read-only destination, an absent destination, an earlier move not finished.
    CHECK(Mover{}.Run(fx, storage::kInternalId, sb.builds).status == storage::MoveStatus::kFailed);
    fx.volumes[1].writable = false;
    CHECK(Mover{}.Run(fx, kSdId, sb.builds).status == storage::MoveStatus::kStorageUnavailable);
    fx.volumes[1].writable = true;
    std::error_code ec;
    fs::rename(fx.sd_app, fx.sd_app.parent_path() / "gone", ec);
    CHECK(Mover{}.Run(fx, kSdId, sb.builds).status == storage::MoveStatus::kStorageUnavailable);
    fs::rename(fx.sd_app.parent_path() / "gone", fx.sd_app, ec);
    WriteAll(fx.game_dir / storage::kMoveJournal, "unreadable");
    CHECK(Mover{}.Run(fx, kSdId, sb.builds).status == storage::MoveStatus::kBusy);
    std::string error;
    CHECK(!storage::BeginInstall(fx.game_dir, fx.volumes, fx.Vol(kSdId), error, sb.builds));
    CHECK(storage::RecoverMove(fx.game_dir, fx.volumes, {}, sb.builds).pending);
    fs::remove(fx.game_dir / storage::kMoveJournal, ec);
    CHECK(sb.ValidAt(storage::RootsFor(fx.Where()), kUs100));

    // An empty location has nothing to move.
    Fixture empty;
    CHECK(Mover{}.Run(empty, kSdId, sb.builds).status == storage::MoveStatus::kFailed);
}

void TestMoveCancelAndCorruption(const SyntheticBuilds& sb) {
    {
        Fixture fx;
        sb.Install(fx.game_dir, kUs100);
        Mover mover;
        mover.progress = [](storage::MoveStage stage, uint64_t, uint64_t) { return stage != storage::MoveStage::kCopying; };
        CHECK(mover.Run(fx, kSdId, sb.builds).status == storage::MoveStatus::kCancelled);
        CHECK(fx.Where().record.internal() && sb.Valid(fx.game_dir, kUs100));
        CHECK(!fx.MoveResidue(fx.sd_app) && !storage::MovePending(fx.game_dir) && fx.PersonalIntact());
    }
    {
        // A copy that differs from its source (bad card, bit flip) is caught by the hash check and thrown away.
        Fixture fx;
        sb.Install(fx.game_dir, kUs100);
        Mover mover;
        bool corrupted = false;
        mover.progress = [&](storage::MoveStage stage, uint64_t, uint64_t) {
            if (stage != storage::MoveStage::kVerifying || corrupted) return true;
            corrupted = true;
            std::error_code ec;
            for (const fs::directory_entry& entry : fs::directory_iterator(fx.sd_app, ec)) {
                if (!Utf8(entry.path().filename()).starts_with(storage::kStagingPrefix)) continue;
                for (const fs::directory_entry& file : fs::recursive_directory_iterator(entry.path(), ec)) {
                    if (!file.is_regular_file(ec) || file.path().filename() == storage::kMarkerFile) continue;
                    std::string content = ReadAll(file.path());
                    if (content.empty()) continue;
                    content[0] = static_cast<char>(content[0] ^ 0x20);
                    WriteAll(file.path(), content);
                }
            }
            return true;
        };
        const storage::MoveResult result = mover.Run(fx, kSdId, sb.builds);
        CHECK(corrupted && result.status == storage::MoveStatus::kFailed && Contains(result.detail, "differs"));
        CHECK(fx.Where().record.internal() && sb.Valid(fx.game_dir, kUs100));
        CHECK(!fx.MoveResidue(fx.sd_app) && !storage::MovePending(fx.game_dir) && fx.PersonalIntact());
    }
}

// Each step failing (an I/O error, a full or removed card) and each step interrupted (the process ended) ends with
// exactly one valid installation active, the original kept until the copy is active, and no leftovers.
void TestMoveFaults(const SyntheticBuilds& sb) {
    const char* steps[] = {"journal copying", "copy prepared", "copy image", "verify", "rename", "record",
                           "journal activated", "cleanup"};
    for (const char* step : steps) {
        const std::string_view name = step;
        const bool after_activation = name == "journal activated" || name == "cleanup";
        const bool rolls_forward = after_activation || name == "rename" || name == "record";
        for (const storage::Fault fault : {storage::Fault::kFail, storage::Fault::kCrash}) {
            const int failures_before = g_failures;
            Fixture fx;
            sb.Install(fx.game_dir, kUs100);
            Mover mover;
            mover.fault_step = step;
            mover.fault = fault;
            const storage::MoveResult result = mover.Run(fx, kSdId, sb.builds);
            const bool crash = fault == storage::Fault::kCrash;
            if (!crash) {
                CHECK(after_activation ? result.status == storage::MoveStatus::kCleanupPending
                                       : result.status == storage::MoveStatus::kFailed);
                CHECK(after_activation == fx.Where().record.volume.starts_with("abcd"));
            }
            // The original stays valid until the record names the copy.
            if (!after_activation && !crash) CHECK(sb.Valid(fx.game_dir, kUs100));
            const storage::Recovery recovery = storage::RecoverMove(fx.game_dir, fx.volumes, {}, sb.builds);
            CHECK(!recovery.pending);
            CHECK(!storage::MovePending(fx.game_dir));
            const storage::Location where = fx.Where();
            const bool expect_sd = rolls_forward && (crash || after_activation);
            CHECK(where.available() && (where.record.volume == kSdId) == expect_sd);
            CHECK(sb.ValidAt(storage::RootsFor(where), kUs100));
            CHECK(expect_sd ? LegacyRemoved(fx.game_dir) : sb.Valid(fx.game_dir, kUs100));
            CHECK(!fx.MoveResidue(fx.sd_app));
            CHECK(fx.PersonalIntact());
            if (g_failures != failures_before) std::printf("  (step %s, %s)\n", step, crash ? "interrupted" : "failed");
        }
    }
}

// Each step's write or sync failing with a real errno through the code that handles it: the status names the cause,
// the original stays active and valid until the record names the copy, and recovery leaves nothing behind.
void TestMoveIoErrors(const SyntheticBuilds& sb) {
    using storage::Fault;
    using storage::MoveStatus;
    struct Case {
        const char* step;
        Fault fault;
        MoveStatus status;
        const char* text;
    };
    const Case cases[] = {
        {"journal copying", Fault::kNoSpace, MoveStatus::kNoSpace, "ENOSPC"},
        {"copy prepared", Fault::kNoSpace, MoveStatus::kNoSpace, "ENOSPC"},
        {"copy image", Fault::kFileTooLarge, MoveStatus::kFileTooLarge, "EFBIG"},
        {"copy prepared", Fault::kIoError, MoveStatus::kFailed, "EIO"},
        {"copy prepared", Fault::kReadOnly, MoveStatus::kStorageUnavailable, "EROFS"},
        {"copy image", Fault::kSyncFailed, MoveStatus::kFailed, "cannot sync"},
        {"verify", Fault::kNoSpace, MoveStatus::kNoSpace, "ENOSPC"},
        {"rename", Fault::kIoError, MoveStatus::kFailed, "EIO"},
        {"record", Fault::kNoSpace, MoveStatus::kNoSpace, "ENOSPC"},
        {"record", Fault::kSyncFailed, MoveStatus::kFailed, "EIO"},
        {"journal activated", Fault::kNoSpace, MoveStatus::kCleanupPending, ""},
    };
    for (const Case& test : cases) {
        const int failures_before = g_failures;
        Fixture fx;
        sb.Install(fx.game_dir, kUs100);
        Mover mover;
        mover.fault_step = test.step;
        mover.fault = test.fault;
        const storage::MoveResult result = mover.Run(fx, kSdId, sb.builds);
        const bool activated = test.status == MoveStatus::kCleanupPending;
        CHECK(result.status == test.status && Contains(result.detail, test.text));
        CHECK(activated == (fx.Where().record.volume == kSdId));
        if (!activated) CHECK(sb.Valid(fx.game_dir, kUs100) && !storage::MovePending(fx.game_dir));
        CHECK(!storage::RecoverMove(fx.game_dir, fx.volumes, {}, sb.builds).pending);
        CHECK(sb.ValidAt(storage::RootsFor(fx.Where()), kUs100) && !fx.MoveResidue(fx.sd_app));
        CHECK(!fs::exists(fx.game_dir / (std::string(storage::kRecordFile) + ".tmp")));
        CHECK(fx.PersonalIntact() && mover.Private(fx));
        if (g_failures != failures_before) std::printf("  (step %s, %s)\n", test.step, test.text);
    }
    TempDir temp;
    const std::error_code eio(EIO, std::generic_category());
    CHECK(storage::StatusOfError(eio, temp.path) == MoveStatus::kFailed);
    CHECK(storage::StatusOfError(eio, temp.path / "removed-card") == MoveStatus::kStorageUnavailable);
    CHECK(storage::StatusOfError(std::make_error_code(std::errc::no_space_on_device), temp.path) == MoveStatus::kNoSpace);
    CHECK(storage::StatusOfError(std::make_error_code(std::errc::file_too_large), temp.path) == MoveStatus::kFileTooLarge);
    CHECK(storage::StatusOfError(std::make_error_code(std::errc::read_only_file_system), temp.path) ==
          MoveStatus::kStorageUnavailable);
}

// The card is pulled out during the copy, and another card is put in before activation: no record ever names a copy
// that is not proven, nothing on the other card is touched, and the copy on the pulled card is cleaned once it is back.
void TestMoveCardRemovedOrReplaced(const SyntheticBuilds& sb) {
    {
        Fixture fx;
        sb.Install(fx.game_dir, kUs100);
        const fs::path away = fx.sd_app.parent_path() / "away";
        Mover mover;
        mover.fault_step = "copy image";
        mover.fault = storage::Fault::kIoError;
        mover.at_fault = [&] { Rename(fx.sd_app, away); };
        const storage::MoveResult result = mover.Run(fx, kSdId, sb.builds);
        CHECK(result.status == storage::MoveStatus::kStorageUnavailable);
        CHECK(fx.Where().record.internal() && sb.Valid(fx.game_dir, kUs100));
        CHECK(storage::MovePending(fx.game_dir)); // the journal waits for the card with its copy
        CHECK(storage::RecoverMove(fx.game_dir, fx.volumes, {}, sb.builds).pending);
        Rename(away, fx.sd_app);
        storage::Refresh(fx.game_dir, fx.volumes, {}, sb.builds);
        CHECK(!storage::MovePending(fx.game_dir) && !fx.MoveResidue(fx.sd_app));
        CHECK(fx.Where().record.internal() && sb.Valid(fx.game_dir, kUs100) && fx.PersonalIntact());
    }
    {
        Fixture fx;
        sb.Install(fx.game_dir, kUs100);
        const fs::path original = fx.sd_app.parent_path() / "original";
        Mover mover;
        mover.fault_step = "record";
        mover.at_fault = [&] {
            Rename(fx.sd_app, original);
            WriteAll(fx.sd_app / "foreign.txt", "another card");
        };
        const storage::MoveResult result = mover.Run(fx, kSdId, sb.builds);
        CHECK(result.status == storage::MoveStatus::kStorageUnavailable && Contains(result.detail, "changed before activation"));
        CHECK(fx.Where().record.internal() && sb.Valid(fx.game_dir, kUs100));
        CHECK(ReadAll(fx.sd_app / "foreign.txt") == "another card" && !storage::MovePending(fx.game_dir));
        Rename(fx.sd_app, fx.sd_app.parent_path() / "foreign");
        Rename(original, fx.sd_app);
        CHECK(fx.PersonalIntact() && fx.Where().record.internal());
    }
    {
        // A copy folder no journal names is removed only with the marker of that move on that volume, or when empty.
        Fixture fx;
        sb.Install(fx.game_dir, kUs100);
        const auto staging = [&](const std::string& move) { return fx.sd_app / (std::string(storage::kStagingPrefix) + move); };
        const auto marker = [](std::string_view volume, const std::string& move) {
            return "storage_id=" + storage::NewStorageId() + "\nvolume=" + std::string(volume) + "\ntransaction=" + move + "\n";
        };
        const std::string ours = storage::NewStorageId(), empty = storage::NewStorageId(), bare = storage::NewStorageId(),
                          other_move = storage::NewStorageId(), other_volume = storage::NewStorageId();
        WriteAll(staging(ours) / "prepared" / "x.bin", "stale");
        WriteAll(staging(ours) / storage::kMarkerFile, marker(kSdId, ours));
        fs::create_directories(staging(empty));
        fx.personal[staging(bare) / "prepared" / "x.bin"] = "no marker";
        fx.personal[staging(other_move) / "x.bin"] = "another move's marker";
        fx.personal[staging(other_move) / storage::kMarkerFile] = marker(kSdId, ours);
        fx.personal[staging(other_volume) / "x.bin"] = "another volume's marker";
        fx.personal[staging(other_volume) / storage::kMarkerFile] = marker(kUsbId, other_volume);
        fx.personal[fx.sd_app / ".dcp-move-notes" / "x.bin"] = "not a move";
        for (const auto& [path, content] : fx.personal) WriteAll(path, content);
        storage::Refresh(fx.game_dir, fx.volumes, {}, sb.builds);
        CHECK(!fs::exists(staging(ours)) && !fs::exists(staging(empty)) && fx.PersonalIntact());
    }
}

// Folders that look like the game's (the prefix, a real name plus a suffix, the right name without this installation's
// marker) survive installs, moves, refreshes and old-copy removal byte for byte.
void TestUnmanagedLookalikes(const SyntheticBuilds& sb) {
    Fixture fx;
    CHECK(InstallTo(fx, sb, kSdId, kUs100));
    const storage::Location sd = fx.Where();
    const fs::path backup = fx.sd_app / (Utf8(sd.record.root.filename()) + "-backup");
    fx.personal[fx.sd_app / "game-0123456789ab" / "keep.txt"] = "no marker";
    fx.personal[fx.sd_app / "game" / "keep.txt"] = "no prefix separator";
    fx.personal[backup / "keep.txt"] = "a copy the player made";
    fx.personal[backup / storage::kMarkerFile] = ReadAll(sd.record.root / storage::kMarkerFile);

    // Listed as old copies, but their folders are not theirs: unmarked, and marked for another volume.
    std::string error;
    std::vector<std::string> claimed;
    for (const std::string& volume : {std::string(), std::string(kUsbId)}) {
        storage::Record record;
        record.volume = kSdId;
        record.kind = VolumeKind::kSdCard;
        record.storage_id = storage::NewStorageId();
        record.root = storage::ExternalRoot(fx.sd_app, record.storage_id);
        fx.personal[record.root / "keep.txt"] = "claimed by the list only";
        if (!volume.empty()) {
            fx.personal[record.root / storage::kMarkerFile] = "storage_id=" + record.storage_id + "\nvolume=" + volume + "\n";
        }
        CHECK(storage::AddRetired(fx.game_dir, record, error));
        claimed.push_back(record.storage_id);
    }
    for (const auto& [path, content] : fx.personal) WriteAll(path, content);
    for (const std::string& id : claimed) CHECK(!storage::RemoveRetired(fx.game_dir, fx.volumes, id, error));
    CHECK(storage::RetiredCopies(fx.game_dir, fx.volumes).empty() && fx.PersonalIntact());

    storage::Refresh(fx.game_dir, fx.volumes, {}, sb.builds);
    CHECK(Mover{}.Run(fx, kUsbId, sb.builds).status == storage::MoveStatus::kMoved);
    CHECK(Mover{}.Run(fx, kSdId, sb.builds).status == storage::MoveStatus::kMoved);
    Mover crashed;
    crashed.fault_step = "record";
    crashed.fault = storage::Fault::kCrash;
    crashed.Run(fx, storage::kInternalId, sb.builds);
    storage::Refresh(fx.game_dir, fx.volumes, {}, sb.builds);
    CHECK(fx.Where().record.internal() && sb.ValidAt(storage::RootsFor(fx.Where()), kUs100) && fx.PersonalIntact());
}

// A move's peak with and without hard links: linked files count once only where links work.
void TestMoveSpaceWithoutLinks(const SyntheticBuilds& sb) {
    Fixture fx;
    sb.Install(fx.game_dir, kUs100);
    AddHardLink(fx.game_dir, sb.builds[kUs100]);
    const storage::InstallSize size = storage::MeasureInstallation(fx.game_dir);
    storage::SpaceNeed need;
    need.payload = size.bytes;
    need.largest_file = size.largest;
    const storage::Destination plain = storage::PlanDestination(fx.Vol(kSdId), need, false, storage::FileSystem::kFat);
    CHECK(plain.required == size.bytes + storage::kInstallMargin && !plain.links);
    need.payload = size.unique;
    const storage::Destination linked = storage::PlanDestination(fx.Vol(kSdId), need, true, storage::FileSystem::kFat);
    CHECK(linked.required <= plain.required);
#ifndef _WIN32
    CHECK(linked.required < plain.required);
#endif
    storage::SpaceNeed update{1ull << 20, 1ull << 10, 5ull << 20, storage::SourceKind::kUpdate};
    storage::SpaceNeed folder_update = update;
    folder_update.kind = storage::SourceKind::kFolder;
    CHECK(storage::RequiredBytes(update, false) - storage::RequiredBytes(update, true) == update.base_bytes);
    CHECK(storage::RequiredBytes(folder_update, false) ==
          storage::kInstallMargin + 2 * folder_update.payload + folder_update.base_bytes);
}

#ifndef _WIN32
// A real EFBIG from the kernel (a file size limit in a child process) in the middle of the copy, not an injected one.
void TestMoveRealFileSizeLimit(const SyntheticBuilds& sb) {
    Fixture fx;
    sb.Install(fx.game_dir, kUs100);
    WriteAll(fx.game_dir / "prepared" / sb.builds[kUs100].folder / "big.bin", std::string(256u << 10, '\x33'));
    std::fflush(nullptr);
    const pid_t child = fork();
    if (child == 0) {
        std::signal(SIGXFSZ, SIG_IGN);
        rlimit limit{64u << 10, 64u << 10};
        setrlimit(RLIMIT_FSIZE, &limit);
        storage::MoveObserver observer;
        const storage::MoveResult result = storage::MoveInstallation(fx.game_dir, fx.volumes, fx.Vol(kSdId), observer, sb.builds);
        _exit(result.status == storage::MoveStatus::kFileTooLarge ? 0 : 10 + int(result.status));
    }
    CHECK(child > 0);
    if (child <= 0) return;
    int status = -1;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (waitpid(child, &status, WNOHANG) == 0) {
        if (std::chrono::steady_clock::now() > deadline) {
            kill(child, SIGKILL);
            waitpid(child, &status, 0);
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    CHECK(fx.Where().record.internal() && sb.Valid(fx.game_dir, kUs100));
    CHECK(!storage::MovePending(fx.game_dir) && !fx.MoveResidue(fx.sd_app) && fx.PersonalIntact());
}
#endif

// Game Storage needs no broad storage permission: only the app's own folders are written, and the Issue #111 sources
// never ask for All files access or name shared storage paths. On POSIX the folders around each app folder are made
// read-only, as they are to an app without that permission, and installing and moving still work.
void TestNoBroadPermission(const SyntheticBuilds& sb) {
    const char* sources[] = {"android/native/game_storage.cpp",
                             "android/native/game_storage.h",
                             "android/native/install_session.cpp",
                             "launcher/android_storage_page.cpp",
                             "android/app/src/main/java/io/github/dragonscrownpropc/StorageVolumes.java",
                             "android/app/src/main/java/io/github/dragonscrownpropc/GameImporter.java",
                             "android/app/src/main/java/io/github/dragonscrownpropc/LauncherActivity.java",
                             "android/app/src/main/java/io/github/dragonscrownpropc/GameActivity.java",
                             "android/app/src/main/java/io/github/dragonscrownpropc/DevLauncherActivity.java"};
    const char* forbidden[] = {"MANAGE_EXTERNAL_STORAGE", "isExternalStorageManager", "getExternalStorageDirectory",
                               "READ_EXTERNAL_STORAGE", "WRITE_EXTERNAL_STORAGE", "\"/sdcard", "\"/storage/"};
    for (const char* source : sources) {
        const std::string text = ReadAll(fs::path(DCP_SOURCE_DIR) / source);
        CHECK(!text.empty());
        for (const char* token : forbidden) {
            if (Contains(text, token)) std::printf("  %s uses %s\n", source, token);
            CHECK(!Contains(text, token));
        }
    }
    Fixture fx;
#ifndef _WIN32
    const fs::path locked[] = {fx.sd_app.parent_path(), fx.usb_app.parent_path()};
    for (const fs::path& dir : locked) chmod(dir.c_str(), 0555);
#endif
    CHECK(InstallTo(fx, sb, kSdId, kUs100));
    CHECK(Mover{}.Run(fx, kUsbId, sb.builds).status == storage::MoveStatus::kMoved);
    CHECK(Mover{}.Run(fx, storage::kInternalId, sb.builds).status == storage::MoveStatus::kMoved);
    CHECK(sb.ValidAt(storage::RootsFor(fx.Where()), kUs100) && fx.PersonalIntact());
#ifndef _WIN32
    for (const fs::path& dir : locked) chmod(dir.c_str(), 0755);
#endif
}

// The destination is absent when the launcher reopens after an interrupted move: nothing is removed anywhere, the game
// still plays from where it was, and the move finishes when the card is back.
void TestRecoveryWaitsForVolume(const SyntheticBuilds& sb) {
    Fixture fx;
    sb.Install(fx.game_dir, kUs100);
    Mover mover;
    mover.fault_step = "record";
    mover.fault = storage::Fault::kCrash;
    mover.Run(fx, kSdId, sb.builds);
    const std::vector<Volume> internal_only = {fx.Vol(storage::kInternalId)};
    const storage::Location during = storage::Refresh(fx.game_dir, internal_only, {}, sb.builds);
    CHECK(storage::MovePending(fx.game_dir));
    CHECK(during.available() && during.record.internal() && sb.Valid(fx.game_dir, kUs100));
    bool copy_kept = false;
    std::error_code ec;
    for (const fs::directory_entry& entry : fs::directory_iterator(fx.sd_app, ec)) {
        const std::string name = Utf8(entry.path().filename());
        copy_kept = copy_kept || (name.starts_with(storage::kRootPrefix) && name != "game-notmanaged");
    }
    CHECK(copy_kept);
    const storage::Location after = storage::Refresh(fx.game_dir, fx.volumes, {}, sb.builds);
    CHECK(!storage::MovePending(fx.game_dir));
    CHECK(after.available() && after.record.volume == kSdId && sb.ValidAt(storage::RootsFor(after), kUs100));
    CHECK(LegacyRemoved(fx.game_dir) && fx.PersonalIntact());
}

void TestRefreshAndAnalysis(const SyntheticBuilds& sb) {
    Fixture fx;
    sb.Install(fx.game_dir, kUs100);
    WriteAll(fx.game_dir / storage::kSourceCopy / "game" / "eboot.bin", "copy");
    std::vector<std::string> lines;
    const storage::Location location =
        storage::Refresh(fx.game_dir, fx.volumes, [&](const std::string& line) { lines.push_back(line); }, sb.builds);
    CHECK(location.available() && location.record.internal() && !location.legacy);
    CHECK(!fs::exists(fx.game_dir / storage::kSourceCopy));
    CHECK(sb.Valid(fx.game_dir, kUs100) && fx.PersonalIntact());
    bool private_log = !lines.empty();
    for (const std::string& line : lines) private_log = private_log && !Contains(line, Utf8(fx.temp.path)) && !Contains(line, kSdId);
    CHECK(private_log);

    const GameRoots roots = android::RootsOf(fx.game_dir);
    const GameBuild& us = sb.builds[kUs100];
    const android::SourceAnalysis same = android::AnalyzeSfo(LayerSfo(us, us.layers.front(), "gd"), roots, sb.builds);
    CHECK(same.ok && same.installed && same.title_installed);
    const GameBuild& jp = sb.builds[kJp103];
    const PackageLayer& jp_update = jp.layers.back();
    const android::SourceAnalysis orphan = android::AnalyzeSfo(LayerSfo(jp, jp_update, "gp"), roots, sb.builds);
    CHECK(orphan.ok && orphan.info.update && !orphan.title_installed && !orphan.base_installed && !orphan.installed);
    sb.Install(fx.game_dir, 2); // JP 1.00, the base of JP 1.03
    const android::SourceAnalysis based = android::AnalyzeSfo(LayerSfo(jp, jp_update, "gp"), roots, sb.builds);
    CHECK(based.base_installed && based.title_installed && based.base_bytes > 0 && !based.installed);
    CHECK(!android::AnalyzeSfo("not an sfo", roots, sb.builds).ok);
}

void TestRemovalSafety() {
    TempDir temp;
    const fs::path parent = temp.path / "a" / "files";
    const fs::path outside = temp.path / "outside";
    WriteAll(outside / "keep.txt", "keep");
    WriteAll(parent / "game-0123456789ab" / "prepared" / "x.bin", "x");
    WriteAll(parent / "user" / "SAVE0.DAT", "save");
    std::string error;
    CHECK(!storage::RemoveManagedChild("", parent / "game-0123456789ab", "game-", error));
    CHECK(!storage::RemoveManagedChild(parent, "", "game-", error));
    CHECK(!storage::RemoveManagedChild("relative", "relative/game-0123456789ab", "game-", error));
    CHECK(!storage::RemoveManagedChild(parent.root_path(), parent.root_path() / "game-x", "game-", error));
    CHECK(!storage::RemoveManagedChild(parent, parent / "user", "game-", error));
    CHECK(!storage::RemoveManagedChild(parent, parent / "game-0123456789ab", "", error));
    CHECK(!storage::RemoveManagedChild(parent, parent / "sub" / "game-0123456789ab", "game-", error));
    CHECK(!storage::RemoveManagedChild(parent, parent / ".." / "game-0123456789ab", "game-", error));
    CHECK(!storage::RemoveManagedChild(parent / "game-0123456789ab", parent / "game-0123456789ab" / "..", "..", error));
    CHECK(!storage::RemoveManagedChild(parent, parent, "files", error));
    CHECK(fs::is_regular_file(parent / "game-0123456789ab" / "prepared" / "x.bin"));
    CHECK(storage::RemoveManagedChild(parent, parent / "game-ffffffffffff", "game-", error)); // absent: nothing to do
#ifndef _WIN32
    std::error_code ec;
    fs::create_directory_symlink(outside, parent / "game-link", ec);
    CHECK(!ec && !storage::RemoveManagedChild(parent, parent / "game-link", "game-", error));
    fs::create_directory_symlink(outside, parent / "game-0123456789ab" / "escape", ec);
    CHECK(!ec);
    CHECK(storage::RemoveManagedChild(parent, parent / "game-0123456789ab", "game-", error));
    CHECK(!fs::exists(parent / "game-0123456789ab"));
    fs::remove(parent / "game-link", ec);
#else
    CHECK(storage::RemoveManagedChild(parent, parent / "game-0123456789ab", "game-", error));
    std::puts("  skipped on Windows: symbolic link removal checks (links need a privilege)");
#endif
    CHECK(ReadAll(outside / "keep.txt") == "keep" && ReadAll(parent / "user" / "SAVE0.DAT") == "save");
}

} // namespace

void RunAndroidStorageTests() {
    const SyntheticBuilds sb;
    TestVolumes();
    TestRecords();
    TestLegacyAndStates(sb);
    TestInstallTargetAndDefaults(sb);
    TestInstallFailureKeepsLocation(sb);
    TestReinstallWhileCardAbsent(sb);
    TestCardIdentity(sb);
    TestSpacePlan();
    TestMoveRoundTrip(sb);
    TestMoveCancelAndCorruption(sb);
    TestMoveFaults(sb);
    TestMoveIoErrors(sb);
    TestMoveCardRemovedOrReplaced(sb);
    TestUnmanagedLookalikes(sb);
    TestMoveSpaceWithoutLinks(sb);
#ifndef _WIN32
    TestMoveRealFileSizeLimit(sb);
#else
    std::puts("  skipped on Windows: the kernel file size limit (EFBIG) check (POSIX only)");
#endif
    TestNoBroadPermission(sb);
    TestRecoveryWaitsForVolume(sb);
    TestRefreshAndAnalysis(sb);
    TestRemovalSafety();
}

} // namespace dcp
