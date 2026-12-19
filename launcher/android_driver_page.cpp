#include "android_driver_page.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <utility>
#include <vector>

#include <imgui.h>

#include "localization/ui_text.h"
#include "mobile_dialog.h"

namespace dcp {
namespace {

constexpr char kAutomaticTopic[] =
    "Recommended. Uses Turnip (Mesa) on Adreno 6xx and 7xx with Android 14 or newer, Turnip Legacy (Mesa) on Android 11 "
    "to 13 or after Turnip (Mesa) failed, Stable Turnip v2 with SYSMEM on Adreno 830 with Android 14 or newer, and the system "
    "driver everywhere else, Mali included. On a phone tested with this game where the system driver fails, it uses the "
    "bundled driver shown to work there.";
constexpr char kSystemTopic[] = "The Vulkan driver of your phone's own Android system.";
constexpr char kTurnipTopic[] = "Mesa's driver for Qualcomm Adreno GPUs. It does not run on Mali.";
constexpr char kPanVkTopic[] =
    "Mesa's experimental driver for Arm Mali GPUs, used when you choose it or on a phone where Automatic recommends it. "
    "Results differ between builds and phones: one can work while another shows a broken picture or stops.";
constexpr char kCompatibilityTopic[] =
    "Only drivers for your GPU family are offered. A GPU its authors declare is not a GPU tested with this game. The "
    "Drivers list shows each driver's details and why one cannot be used.";
constexpr char kImportTopic[] =
    "Packages (.zip or .adpkg.zip in the AdrenoTools layout) are third-party native code: import only from sources you "
    "trust. An import never replaces a bundled driver and is used only when you choose it.";
constexpr char kRecoveryTopic[] =
    "A driver that fails before the first frame is skipped at the next start, which uses a safe driver until you retry "
    "it or choose another. A first frame does not mean a correct picture: under Last game start you can mark its "
    "picture as correct or as a problem.";
constexpr char kDiagnosticsTopic[] =
    "For a black or broken picture, capture screen samples at one game start. That start stalls for its first seconds; "
    "the log collector downloads the samples.";
constexpr const char* kMemoryModeHelp[] = {
    "Automatic: chooses the appropriate rendering memory mode for your GPU and driver.",
    "GMEM: uses the GPU's internal memory and may improve performance.",
    "SYSMEM: uses system memory and may prevent graphics issues with some drivers."};
constexpr char kImportDriverQuestion[] =
    "Drivers are third-party native code that runs with the game. Import a driver package from a source you trust?";

constexpr size_t kShortNameLimit = 32;

std::string Lower(std::string_view text) {
    std::string out(text);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool CommitId(std::string_view word) {
    if (word.size() < 7 || word.size() > 40) return false;
    bool digit = false, letter = false;
    for (const char c : word) {
        if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
        (std::isdigit(static_cast<unsigned char>(c)) ? digit : letter) = true;
    }
    return digit && letter;
}

// "26.3", "v2.0.0", "r9"
bool VersionWord(std::string_view word) {
    if (word.size() > 1 && (word.front() == 'v' || word.front() == 'r')) word.remove_prefix(1);
    return !word.empty() && std::isdigit(static_cast<unsigned char>(word.front()));
}

// The name without bracketed notes, descriptive tails, commit ids, branch names and Vulkan versions.
std::vector<std::string> NameWords(std::string_view name) {
    std::string flat;
    int depth = 0;
    for (const char c : name) {
        if (c == '(' || c == '[' || c == '{') {
            ++depth;
        } else if (c == ')' || c == ']' || c == '}') {
            if (depth > 0) --depth;
        } else if (depth == 0) {
            flat += c == '_' || c == '\t' ? ' ' : c;
        }
    }
    for (const char* tail : {" - ", " | ", " \xE2\x80\x93 ", " \xE2\x80\x94 ", ", ", " for "}) {
        if (const size_t at = flat.find(tail); at != std::string::npos && at >= 5) flat.resize(at);
    }
    std::vector<std::string> words;
    bool vulkan = false;
    for (size_t at = 0; at < flat.size();) {
        const size_t end = std::min(flat.find(' ', at), flat.size());
        const std::string word = flat.substr(at, end - at);
        at = end + 1;
        if (word.empty()) continue;
        const std::string lower = Lower(word);
        if (std::exchange(vulkan, lower == "vulkan") && VersionWord(word)) {
            if (!words.empty() && Lower(words.back()) == "vulkan") words.pop_back();
            continue;
        }
        if (CommitId(word) || lower == "main" || lower.rfind("git-", 0) == 0 || word.front() == '@') continue;
        words.push_back(word);
    }
    return words;
}

std::string Join(const std::vector<std::string>& words) {
    std::string out;
    for (const std::string& word : words) out += (out.empty() ? "" : " ") + word;
    return out;
}

const char* PictureMark(const std::string& verdict) {
    return verdict == "good" ? "(picture OK)" : verdict == "bad" ? "(picture problem)" : nullptr;
}

bool WideButton(const char* label, float height) { return ImGui::Button(label, ImVec2(-FLT_MIN, height)); }

// A tree node never wraps its label, so a long driver name would scroll the whole dialog sideways.
std::string WrappedNodeLabel(const std::string& label) {
    const float width =
        ImGui::GetContentRegionAvail().x - ImGui::GetTreeNodeToLabelSpacing() - ImGui::GetStyle().FramePadding.x;
    const char* at = label.c_str();
    const char* const end = at + label.size();
    std::string out;
    while (at < end) {
        const char* stop = ImGui::GetFont()->CalcWordWrapPosition(ImGui::GetFontSize(), at, end, width);
        out.append(at, stop);
        for (at = stop; at < end && *at == ' ';) ++at;
        if (at < end) out += '\n';
    }
    return out;
}

} // namespace

std::string ShortDriverName(const android_driver::Entry& entry) {
    std::vector<std::string> words = NameWords(entry.name);
    if (words.empty()) words = {entry.name};
    const std::string base = Lower(Join(words));
    if ((base == "panvk" || base == "turnip" || base == "mesa panvk" || base == "mesa turnip" || base == "mesa") &&
        !entry.author.empty() && entry.author.size() <= 16 && Lower(entry.author).find("mesa") == std::string::npos) {
        words.push_back(entry.author);
    }
    std::string name = Join(words);
    const bool versioned = std::any_of(words.begin(), words.end(), [](const std::string& w) { return VersionWord(w); });
    const std::string& version = entry.version;
    const bool usable = !version.empty() && version.size() <= 16 && version != "unknown" &&
                        Lower(version).rfind("vulkan", 0) != 0 &&
                        std::any_of(version.begin(), version.end(),
                                    [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; });
    if (!versioned && usable) name += " " + version;
    if (name.size() > kShortNameLimit) {
        size_t cut = name.rfind(' ', kShortNameLimit);
        if (cut == std::string::npos || cut < kShortNameLimit / 2) cut = kShortNameLimit;
        while (cut > 0 && (static_cast<unsigned char>(name[cut]) & 0xC0) == 0x80) --cut;
        name = name.substr(0, cut) + "\xE2\x80\xA6";
    }
    return name;
}

std::string DriverChoiceLabel(const android_driver::Catalog& catalog, const android_driver::Entry& entry) {
    if (!entry.Imported()) return entry.Label();
    const std::string name = ShortDriverName(entry);
    std::string label = name + " (" + Tr("Imported") + ")";
    for (const android_driver::Entry& other : catalog.drivers) {
        if (other.Imported() && other.id != entry.id && ShortDriverName(other) == name) {
            label += " \xC2\xB7 " + (entry.sha.empty() ? entry.id : entry.sha).substr(0, 4);
            break;
        }
    }
    return label;
}

std::vector<const android_driver::Entry*> DriversByName(const android_driver::Catalog& catalog) {
    std::vector<std::pair<std::string, const android_driver::Entry*>> named;
    for (const android_driver::Entry& entry : catalog.drivers) {
        named.emplace_back(Lower(DriverChoiceLabel(catalog, entry)), &entry);
    }
    std::stable_sort(named.begin(), named.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<const android_driver::Entry*> entries;
    for (const auto& [name, entry] : named) entries.push_back(entry);
    return entries;
}

void AndroidDriverPage::Command(const std::string& command) {
    busy = true;
    remove_.clear();
    waiting_ = command;
    asked_at_ = -1.0;
    asked_ = true;
    send_(command);
}

void AndroidDriverPage::OfferImported() {
    imported_id_ = catalog.imported_id;
    open_imported_ = true;
}

std::string AndroidDriverPage::AndroidName() const {
    return android_release.empty() ? std::string("Android") : "Android " + android_release;
}

const android_driver::Entry* AndroidDriverPage::DriverOfKey(std::string_view key) const {
    for (const android_driver::Entry& entry : catalog.drivers) {
        if (!entry.id.empty() && entry.Key() == key) return &entry;
    }
    return nullptr;
}

std::string AndroidDriverPage::LastUsedLabel() const {
    const std::string last = android_gpu::LastUsed(record);
    if (last.empty()) return {};
    const android_driver::Entry* entry = DriverOfKey(record.driver_key);
    return entry && entry->Imported() ? DriverChoiceLabel(catalog, *entry) : TrValue(last);
}

// The version belongs to the driver that reported it, never to the one selected since.
std::string AndroidDriverPage::LastVulkanVersion() const {
    if (record.api.empty()) return Tr("Not started yet");
    return record.api + " (" + LastUsedLabel() + ")";
}

std::string AndroidDriverPage::Incompatibility(const android_driver::Entry& entry) const {
    return android_driver::Incompatibility(entry, device);
}

std::string AndroidDriverPage::ChoiceLabel() const {
    const android_driver::Entry* selected = catalog.Selected();
    return selected ? DriverChoiceLabel(catalog, *selected) : std::string(Tr(android_driver::ChoiceName(catalog)));
}

void AndroidDriverPage::Select(const android_driver::Entry& entry) {
    const std::string id = entry.RequestId();
    Command(std::string("select ") + entry.Request() + (id.empty() ? "" : " " + id));
}

void AndroidDriverPage::Selector(trg::Ui& ui) {
    std::string current = ChoiceLabel();
    const android_driver::Entry* selected = catalog.Selected();
    if (selected && !Incompatibility(*selected).empty()) current += std::string(" ") + Tr("(incompatible)");
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##gpu_driver", current.c_str(), ImGuiComboFlags_HeightLarge)) {
        const auto option = [&](const std::string& label, const std::string& request, const std::string& id) {
            const bool chosen = request == catalog.request && (id.empty() || id == catalog.selected_id);
            if (trg::Selectable((label + "##" + request + id).c_str(), chosen) && !chosen) {
                Command("select " + request + (id.empty() ? "" : " " + id));
            }
        };
        option(Tr("Automatic (Recommended)"), "auto", "");
        option(Tr("System Driver"), "system", "");
        for (const android_driver::Entry* listed : DriversByName(catalog)) {
            const android_driver::Entry& entry = *listed;
            if (android_driver::Relevant(entry, device) && Incompatibility(entry).empty()) {
                std::string label = DriverChoiceLabel(catalog, entry);
                if (catalog.FailureOf(entry.Key())) label += std::string(" ") + Tr("(failed)");
                if (const char* mark = PictureMark(catalog.RatingOf(entry.Key()))) label += std::string(" ") + Tr(mark);
                if (android_driver::Suggested(entry, device)) label += std::string(" ") + Tr("(suggested for this GPU)");
                option(label, entry.Request(), entry.RequestId());
            }
        }
        ImGui::EndCombo();
    }
    const std::string predicted = android_driver::PredictedDriver(catalog, next);
    if (!predicted.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().dim);
        ImGui::TextWrapped("%s", TrValue(predicted).c_str());
        ImGui::PopStyleColor();
    }
    if (const std::string memory = android_driver::PredictedMemory(catalog, next); !memory.empty()) {
        const std::string text = std::string(Tr("GPU Memory Mode")) + ": " + Tr(memory.c_str());
        ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().dim);
        ImGui::TextWrapped("%s", text.c_str());
        ImGui::PopStyleColor();
    }
}

void AndroidDriverPage::Suggestion(trg::Ui& ui) {
    for (const android_driver::Entry* listed : DriversByName(catalog)) {
        const android_driver::Entry& entry = *listed;
        if (!android_driver::Suggested(entry, device) || catalog.Selected() == &entry ||
            android_driver::AutoUses(catalog, next, entry)) {
            continue;
        }
        const std::string text = std::string(Tr("Suggested for this GPU (experimental, chosen by you):")) + " " +
                                 entry.Label();
        ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().dim);
        ImGui::TextWrapped("%s", text.c_str());
        ImGui::PopStyleColor();
    }
}

// Only for a selected bundled Turnip that accepts TU_DEBUG rendering modes; GMEM is left out where it cannot work.
void AndroidDriverPage::MemoryMode(trg::Ui& ui) {
    const android_driver::Entry* entry = android_driver::MemoryEntry(catalog, device);
    if (!entry) return;
    const bool needs_sysmem = android_driver::NamesGpu(entry->sysmem_gpus, device);
    const std::string& mode = catalog.memory_mode;
    ImGui::TextWrapped("%s", Tr("GPU Memory Mode"));
    const char* current = mode == "gmem"     ? "GMEM (GPU Internal Memory)"
                          : mode == "sysmem" ? "SYSMEM (System Memory)"
                                             : "Automatic (Recommended)";
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##gpu_memory_mode", Tr(current))) {
        const auto option = [&](const char* label, const char* value, bool chosen) {
            if (trg::Selectable(Tr(label), chosen) && !chosen) Command(std::string("memory ") + value);
        };
        option("Automatic (Recommended)", "auto", mode.empty());
        if (!needs_sysmem) option("GMEM (GPU Internal Memory)", "gmem", mode == "gmem");
        option("SYSMEM (System Memory)", "sysmem", mode == "sysmem");
        ImGui::EndCombo();
    }
    if (!needs_sysmem) return;
    ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().dim);
    ImGui::TextWrapped("%s", Tr("This driver uses SYSMEM on this GPU."));
    ImGui::PopStyleColor();
}

// A driver that failed at an earlier start: the game starts on a safe one until the player retries it.
void AndroidDriverPage::RecoveryCard(trg::Ui& ui) {
    const android_driver::Failure* failure = nullptr;
    if (const android_driver::Entry* selected = catalog.Selected()) failure = catalog.FailureOf(selected->Key());
    if (!failure && catalog.request == "auto") {
        for (const android_driver::Entry& entry : catalog.drivers) {
            if (!entry.Imported() && !entry.Extra() && (failure = catalog.FailureOf(entry.Key()))) break;
        }
    }
    if (!failure) return;
    const std::string detail = std::string(Tr("The next game start uses:")) + " " +
                               (next.name.empty() ? Tr("System Driver") : next.name);
    ui.StatusCard(trg::Status::kAttention, Tr("A GPU driver failed at an earlier start"), detail.c_str());
    if (ui.ButtonRow("Retry driver", nullptr, "Retry")) Command("retry " + failure->key);
}

// Said only when the next start cannot load what the player chose; recovery has its own card.
void AndroidDriverPage::DeviationNote(trg::Ui& ui) {
    if (android_driver::DeviationOf(catalog, next) != android_driver::Deviation::kCannotLoad) return;
    std::string text = Tr("The selected driver cannot be used here, so the game will not start. Choose another one.");
    if (const android_driver::Entry* selected = catalog.Selected()) {
        if (const std::string why = Incompatibility(*selected); !why.empty()) text += "\n" + why;
    }
    ImGui::PushStyleColor(ImGuiCol_Text, ui.theme().warn_dot);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

std::string AndroidDriverPage::Requirements() const {
    std::string text;
    for (const android_driver::Entry* listed : DriversByName(catalog)) {
        const android_driver::Entry& entry = *listed;
        if (entry.Imported() || entry.min_api <= 0) continue;
        text += entry.Label() + ": " + Tr("Android API") + " " + std::to_string(entry.min_api) + "+\n";
    }
    return text + Tr("Your Android") + ": " + AndroidName() + " (API " + std::to_string(device.api_level) + ")";
}

std::string AndroidDriverPage::Technical(const android_driver::Entry& entry, const std::string& why) const {
    std::string text = std::string(Tr(entry.Imported() ? "Imported" : "Bundled")) + "  \xC2\xB7  " +
                       Tr(android_driver::FamilyName(entry.family));
    const auto line = [&text](const char* label, const std::string& value) {
        if (!value.empty()) text += "\n" + std::string(Tr(label)) + " " + value;
    };
    if (entry.Imported()) line("Package name:", entry.name);
    line("Version:", entry.version);
    line("Vendor:", entry.vendor);
    line("Author:", entry.author);
    if (entry.min_api > 0) line("Android API", std::to_string(entry.min_api) + "+");
    if (entry.experimental) text += "\n" + std::string(Tr("Experimental"));
    line("GPUs:", entry.gpus);
    line("GPU memory modes:", entry.memory_modes);
    if (android_driver::NamesGpu(entry.sysmem_gpus, device)) text += "\n" + std::string(Tr("This driver uses SYSMEM on this GPU."));
    line("Library:", entry.library);
    if (!entry.sha.empty()) text += "\nSHA-256 " + entry.sha;
    if (!entry.description.empty()) text += "\n" + entry.description;
    if (const android_driver::Failure* failure = catalog.FailureOf(entry.Key())) {
        line("Failed at an earlier start:", failure->reason);
    }
    if (const char* mark = PictureMark(catalog.RatingOf(entry.Key()))) text += "\n" + std::string(Tr(mark));
    if (entry.Extra() && !entry.stable_id.empty() && entry.stable_id == catalog.recommended_id) {
        line("Automatic uses it on this device:", catalog.recommended_why);
    }
    if (!why.empty()) {
        line("Incompatible:", why);
    } else if (const auto fit = android_driver::Fit(entry, device); fit.fit == DcpVulkanDriver::Fit::Declared) {
        line("Declared by its upstream for this GPU (not validated on this device):", fit.why);
    } else {
        line("Compatibility unknown:", fit.why);
    }
    return text;
}

void AndroidDriverPage::DriverEntry(const android_driver::Entry& entry, const std::string& why, float height) {
    ImGui::PushID(entry.Key().c_str());
    const std::string label = WrappedNodeLabel(DriverChoiceLabel(catalog, entry));
    if (ImGui::TreeNodeEx("##driver", ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_SpanAvailWidth, "%s", label.c_str())) {
        ImGui::TextWrapped("%s", Technical(entry, why).c_str());
        if (entry.Imported() && remove_ == entry.id) {
            if (WideButton(Tr("Confirm removal"), height)) Command("remove " + entry.id);
            if (WideButton(Tr("Cancel"), height)) remove_.clear();
        } else if (entry.Imported() && WideButton(Tr("Remove"), height)) {
            remove_ = entry.id;
        }
        ImGui::TreePop();
    }
    ImGui::PopID();
}

void AndroidDriverPage::DriverList(float height) {
    std::vector<std::pair<const android_driver::Entry*, std::string>> unusable;
    for (const android_driver::Entry* listed : DriversByName(catalog)) {
        const android_driver::Entry& entry = *listed;
        if (!android_driver::Relevant(entry, device)) continue;
        const std::string why = Incompatibility(entry);
        if (why.empty()) {
            DriverEntry(entry, why, height);
        } else {
            unusable.emplace_back(&entry, why);
        }
    }
    if (unusable.empty()) return;
    ImGui::TextWrapped("%s", Tr("Incompatible with this device"));
    for (const auto& [entry, why] : unusable) DriverEntry(*entry, why, height);
}

void AndroidDriverPage::Recovery(float height) {
    for (const android_driver::Failure& failure : catalog.failures) {
        const android_driver::Entry* entry = DriverOfKey(failure.key);
        ImGui::PushID(failure.key.c_str());
        ImGui::TextWrapped("%s: %s", entry ? DriverChoiceLabel(catalog, *entry).c_str() : failure.key.c_str(),
                           failure.reason.c_str());
        if (WideButton(Tr("Retry"), height)) Command("retry " + failure.key);
        ImGui::PopID();
    }
    if (WideButton(Tr("Restore Automatic"), height)) Command("select auto");
    if (WideButton(Tr("Restore System Driver"), height)) Command("select system");
}

// A first frame proves only that a driver starts; the player says whether the last start's picture was right.
void AndroidDriverPage::LastStart(float height) {
    const std::string& key = record.driver_key;
    const std::string last = LastUsedLabel();
    if (!key.empty() && !last.empty()) {
        const std::string verdict = catalog.RatingOf(key);
        const char* state = verdict == "good" ? "Marked correct" : verdict == "bad" ? "Marked as a problem" : "Not marked";
        ImGui::TextWrapped("%s: %s  \xC2\xB7  %s", Tr("Picture at the last start"), last.c_str(), Tr(state));
        const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
        if (ImGui::Button(Tr("Correct"), ImVec2(half, height))) {
            Command("rate " + key + (verdict == "good" ? " clear" : " good"));
        }
        ImGui::SameLine();
        if (ImGui::Button(Tr("Problem"), ImVec2(half, height))) {
            Command("rate " + key + (verdict == "bad" ? " clear" : " bad"));
        }
    }
    if (WideButton(Tr("Capture next start"), height)) Command("diagnose");
}

// The "i" beside the section title and everything it opens.
void AndroidDriverPage::Info(trg::Ui& ui) {
    const float line = ImGui::GetItemRectSize().y;
    const MobileDialogStyle style = MobileDialogStyleFor(ui.theme(), ui.fonts(), ui.scale());
    const float size = std::max(style.touch_height, line);
    ImGui::SameLine();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - (size - line) * 0.5f);
    const bool open = InfoButton("##gpu_driver_info", size, line * 0.85f, ui.theme()) ||
                      std::exchange(open_details_, false);
    const std::string vulkan = record.api.empty() ? std::string(Tr("Known after the game starts once"))
                                                  : std::string(Tr("Reported at the last game start:")) + " " +
                                                        LastVulkanVersion();
    const float height = style.touch_height;
    std::vector<MobileTopic> topics = {
        {"Drivers", "", [&] { DriverList(height); }},
        {"Failure recovery", Tr(kRecoveryTopic), [&] { Recovery(height); }},
        {"Last game start", vulkan, [&] { LastStart(height); }},
        {"Automatic", Tr(kAutomaticTopic)},
        {"System Driver", Tr(kSystemTopic)},
        {"Turnip", Tr(kTurnipTopic)},
        {"PanVK", Tr(kPanVkTopic)},
        {"Compatibility", Tr(kCompatibilityTopic)},
        {"Android requirements", Requirements()},
        {"Imported drivers", Tr(kImportTopic)},
        {"Graphics diagnostics", Tr(kDiagnosticsTopic)}};
    if (android_driver::MemoryEntry(catalog, device)) {
        std::string help;
        for (const char* line : kMemoryModeHelp) help += std::string(help.empty() ? "" : "\n") + Tr(line);
        topics.insert(topics.begin() + 3, MobileTopic{"GPU Memory Mode", std::move(help)});
    }
    MobileTopicDialog("##gpu_driver_topics", open, Tr("GPU Driver"), topics, style, busy);
}

void AndroidDriverPage::ImportedDialog(trg::Ui& ui) {
    if (imported_id_.empty()) return;
    const android_driver::Entry* imported = nullptr;
    for (const android_driver::Entry& entry : catalog.drivers) {
        if (entry.Imported() && entry.id == imported_id_) imported = &entry;
    }
    if (!imported) {
        imported_id_.clear();
        return;
    }
    const std::string why = Incompatibility(*imported);
    std::string text = ShortDriverName(*imported);
    if (!imported->version.empty() && imported->version != "unknown") {
        text += "\n" + std::string(Tr("Version:")) + " " + imported->version;
    }
    if (!why.empty()) text += "\n" + std::string(Tr("Incompatible:")) + " " + why;
    const MobileChoice use[] = {{Tr("Use this driver"), ChoiceIcon::kNone}};
    const std::span<const MobileChoice> choices =
        why.empty() ? std::span<const MobileChoice>(use) : std::span<const MobileChoice>();
    const auto picked =
        MobileChoiceDialog("##gpu_driver_imported", std::exchange(open_imported_, false), Tr("Driver imported"),
                           text.c_str(), choices, MobileDialogStyleFor(ui.theme(), ui.fonts(), ui.scale()), "Close");
    if (!picked) return;
    if (*picked == 0) Select(*imported);
    imported_id_.clear();
}

void AndroidDriverPage::Fail(const std::string& reason) {
    if (log_) log_(reason);
    if (!catalog.known) error_ = reason;
}

void AndroidDriverPage::Poll(double now) {
    if (!asked_) Command("refresh");
    if (!busy || waiting_ == "import") return; // the file picker stays open as long as the player likes
    if (asked_at_ < 0.0) {
        asked_at_ = now;
    } else if (now - asked_at_ >= kAnswerSeconds) {
        busy = false;
        Fail("no answer to the driver command \"" + waiting_ + "\"");
    }
}

bool AndroidDriverPage::Receive(bool ok, const std::string& text, const std::string& message) {
    busy = false;
    if (!text.empty()) {
        android_driver::Catalog read = android_driver::Parse(text);
        if (read.known) {
            catalog = std::move(read);
            error_.clear();
            return true;
        }
        Fail("the driver catalog could not be read (" + std::to_string(text.size()) + " bytes)");
    } else if (!ok || !catalog.known) {
        Fail(message.empty() ? std::string("the app answered without a driver catalog") : message);
    }
    return false;
}

void AndroidDriverPage::Shortcut(trg::Ui& ui, const std::function<void()>& change) {
    std::string driver = catalog.known ? ChoiceLabel()
                         : std::string(Tr(error_.empty() ? "Reading the installed drivers..."
                                                        : "The installed drivers could not be listed"));
    const std::string predicted = android_driver::PredictedDriver(catalog, next);
    if (!predicted.empty()) driver = std::string(Tr("Automatic")) + " (" + TrValue(predicted) + ")";
    ui.Row("GPU Driver", driver.c_str());
    ImGui::PushID("gpu_driver_change");
    if (ImGui::Button(Tr("Change"), ImVec2(-FLT_MIN, 0))) change();
    ImGui::PopID();
    ui.EndRows();
}

void AndroidDriverPage::Rows(trg::Ui& ui) {
    ui.Heading("GPU Driver");
    Info(ui);
    if (!catalog.known) {
        if (error_.empty()) {
            ui.Info("Vulkan driver", Tr("Reading the installed drivers..."));
        } else {
            if (ui.ButtonRow("The installed drivers could not be listed",
                             "The game chooses its driver automatically until they are.", "Retry")) {
                error_.clear();
                Command("refresh");
            }
            ui.EndRows();
            ui.Help(error_.c_str());
        }
        ui.EndRows();
        return;
    }
    RecoveryCard(ui);
    ui.EndRows();
    ImGui::BeginDisabled(busy);
    if (!busy && std::exchange(focus_, false)) {
        ImGui::SetScrollY(0.0f);
        ImGui::SetKeyboardFocusHere();
    }
    Selector(ui);
    MemoryMode(ui);
    Suggestion(ui);
    DeviationNote(ui);
    const std::string last = LastUsedLabel();
    const std::string gpu = android_driver::PhysicalGpu(gl_renderer, device);
    ui.InfoGrid({{"Last used driver", last.empty() ? std::string(Tr("Not started yet")) : last},
                 {"Your GPU", gpu.empty() ? std::string(Tr("Unknown")) : gpu},
                 {"Your Android", AndroidName()}});
    ui.Help(Tr("Changes apply on the next game launch"));
    if (ui.ConfirmRow("Import Driver", nullptr, "Import...", kImportDriverQuestion, "Import", "Cancel")) {
        Command("import");
    }
    ui.EndRows();
    ImGui::EndDisabled();
    ImportedDialog(ui);
}

} // namespace dcp
