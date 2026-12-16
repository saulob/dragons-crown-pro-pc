#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <trg/launcher.h>

#include "android_driver_catalog.h"
#include "android_gpu_record.h"

namespace dcp {

// A driver's name and version short enough for a selector, taken from its own metadata only.
std::string ShortDriverName(const android_driver::Entry& entry);
// The same as the selector lists it: imported packages are marked, and ones that would read alike get a hash prefix.
std::string DriverChoiceLabel(const android_driver::Catalog& catalog, const android_driver::Entry& entry);
// The catalog's drivers in the order they are listed: by that label, ignoring case. The catalog keeps its own order.
std::vector<const android_driver::Entry*> DriversByName(const android_driver::Catalog& catalog);

// The GPU Driver section of the Android launcher. It draws what the app and the game reported and sends commands; the app
// is the only writer of the choice. Nothing here needs Android, so headless tests draw it.
class AndroidDriverPage {
public:
    using Sink = std::function<void(const std::string&)>;
    static constexpr double kAnswerSeconds = 20.0;

    // Required here: a command with nowhere to go would wait for an answer forever.
    explicit AndroidDriverPage(Sink send, Sink log = {}) : send_(std::move(send)), log_(std::move(log)) {}

    android_driver::Catalog catalog;
    android_driver::Device device;
    android_driver::Next next;
    AndroidGpuRecord record; // of the last game start
    std::string gl_renderer, android_release;
    bool busy = false; // a command is waiting for its answer

    void Command(const std::string& command);
    // Asks for the catalog on the first call and gives up on an unanswered command.
    void Poll(double now);
    // True when `text` is a catalog and replaced the current one.
    bool Receive(bool ok, const std::string& text, const std::string& message);
    const std::string& failure() const { return error_; } // why there is no catalog; empty while reading
    void OfferImported(); // the next frame offers the package in catalog.imported_id
    void FocusSelector() { focus_ = true; }
    void OpenDetails() { open_details_ = true; }

    void Rows(trg::Ui& ui);
    // Play's shortcut: what is chosen, and under Automatic what it is expected to load; `change` opens the section.
    void Shortcut(trg::Ui& ui, const std::function<void()>& change);

    std::string AndroidName() const;
    std::string LastVulkanVersion() const;
    const android_driver::Entry* DriverOfKey(std::string_view key) const;

private:
    std::string Incompatibility(const android_driver::Entry& entry) const;
    std::string ChoiceLabel() const;
    std::string LastUsedLabel() const;
    std::string Requirements() const;
    std::string Technical(const android_driver::Entry& entry, const std::string& why) const;
    void Select(const android_driver::Entry& entry);
    void Selector(trg::Ui& ui);
    void Suggestion(trg::Ui& ui);
    void MemoryMode(trg::Ui& ui);
    void RecoveryCard(trg::Ui& ui);
    void DeviationNote(trg::Ui& ui);
    void Info(trg::Ui& ui);
    void ImportedDialog(trg::Ui& ui);
    void DriverList(float height);
    void DriverEntry(const android_driver::Entry& entry, const std::string& why, float height);
    void Recovery(float height);
    void LastStart(float height);
    void Fail(const std::string& reason);

    Sink send_, log_;
    std::string imported_id_, remove_, waiting_, error_;
    double asked_at_ = -1.0;
    bool asked_ = false;
    bool open_imported_ = false, open_details_ = false, focus_ = false;
};

} // namespace dcp
