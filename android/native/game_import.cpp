// SPDX-License-Identifier: GPL-2.0-or-later
#include "game_import.h"

#include "boot_tables.h"
#include "game_files.h"
#include "game_profile.h"
#include "game_storage.h"
#include "install_session.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <unistd.h>

namespace {

bool IsTarget(const dcp::GameBuild& build) {
    return std::strcmp(build.title_id, "CUSA10454") == 0 && std::strcmp(dcp::FinishedLayer(build).app_ver, "01.00") == 0;
}

uint64_t JsonInteger(const std::string& text, const std::string& key) {
    const std::string quoted = "\"" + key + "\"";
    size_t at = text.find(quoted);
    if (at == std::string::npos) return 0;
    at = text.find(':', at + quoted.size());
    return at == std::string::npos ? 0 : std::strtoull(text.c_str() + at + 1, nullptr, 10);
}

void Append(std::string& report, const std::string& line) {
    report += line;
    report += '\n';
}

void Copy(const std::string& text, char* out, size_t size) {
    if (!out || !size) return;
    const size_t n = std::min(text.size(), size - 1);
    std::memcpy(out, text.data(), n);
    out[n] = 0;
}

} // namespace

extern "C" int dcp_boot_header_read(const char* boot_bin, DcpBootHeader* out, char* error, size_t error_size) {
    FILE* f = std::fopen(boot_bin, "rb");
    if (!f) {
        Copy("cannot open boot.bin", error, error_size);
        return -1;
    }
    BootTables tables;
    const char* why = boot_tables_read_header(f, &tables);
    if (!why) why = boot_tables_read_tables(f, static_cast<uint64_t>(sysconf(_SC_PAGESIZE)), &tables);
    std::fclose(f);
    if (!why && out) {
        *out = DcpBootHeader {tables.size, tables.entry, tables.segment_count, tables.reloc_count, tables.import_count,
                              tables.capabilities, tables.module_count, tables.binding_count};
    }
    boot_tables_free(&tables);
    if (why) Copy(why, error, error_size);
    return why ? -1 : 0;
}

extern "C" DcpGameState dcp_game_check(const char* game_dir, char* report_out, size_t report_size) {
    std::string report;
    auto done = [&](DcpGameState state) {
        Copy(report, report_out, report_size);
        return state;
    };
    namespace fs = std::filesystem;
    const fs::path root = game_dir ? game_dir : "";
    const dcp::android::storage::Location location = dcp::android::storage::Resolve(root);
    if (!location.available()) {
        Append(report, std::string("game storage unavailable: ") +
                           dcp::android::storage::LogName(location.record.kind, location.record.volume) + ", " +
                           location.reason);
        return done(DCP_GAME_STORAGE_UNAVAILABLE);
    }
    const dcp::GameRoots roots = dcp::android::storage::RootsFor(location);
    const dcp::GameBuild* last = dcp::LastPreparedBuild(roots);
    if (!last) {
        std::error_code ec;
        const bool earlier_layout = fs::is_regular_file(root / DCP_GAME_IMAGE_DIR / "boot.bin", ec);
        Append(report, earlier_layout ? "installed game: files from an earlier Android import layout; import the game"
                                        " again with Import PKG, Import Game Folder or Import Prepared Game"
                                      : "installed game: none (no complete prepared build)");
        return done(DCP_GAME_MISSING);
    }
    const dcp::GamePaths paths = dcp::BuildPaths(roots, *last);
    const dcp::GameCheck check = dcp::CheckGameFiles(paths, dcp::SupportedBuilds(), true);
    Append(report, std::string("installed game: ") + last->label + ", region " + last->region + ", version " +
                       dcp::BuildMetadataText(*last) + ", files " + dcp::StateName(check.state));
    if (!check.detail.empty()) Append(report, "detail: " + check.detail);
    if (!check.eboot_sha256.empty()) Append(report, "eboot.bin SHA-256: " + check.eboot_sha256);
    if (check.state == dcp::GameFileState::kDifferentVersion) return done(DCP_GAME_UNSUPPORTED);
    if (check.state != dcp::GameFileState::kValid || !check.build) return done(DCP_GAME_INVALID);

    std::string json;
    {
        std::ifstream file(paths.image_dir / "image.json", std::ios::binary);
        json.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }
    DcpBootHeader header {};
    char error[128];
    if (dcp_boot_header_read((paths.image_dir / "boot.bin").string().c_str(), &header, error, sizeof(error)) != 0) {
        Append(report, std::string("boot.bin: ") + error);
        return done(DCP_GAME_INVALID);
    }
    Append(report, "boot.bin: image " + std::to_string(header.image_size) + " bytes, " +
                       std::to_string(header.segment_count) + " segments, " + std::to_string(header.module_count) +
                       " modules, " + std::to_string(header.import_count) + " imports, " +
                       std::to_string(header.reloc_count) + " relocations");
    const uint64_t image_bytes = JsonInteger(json, "image_bytes");
    if (image_bytes && image_bytes != header.image_size) {
        Append(report, "boot.bin does not match image.json (image_bytes " + std::to_string(image_bytes) + ")");
        return done(DCP_GAME_INVALID);
    }
    Append(report, dcp::android::RuntimeStatus(check.build));
    return done(IsTarget(*check.build) ? DCP_GAME_TARGET : DCP_GAME_OTHER_BUILD);
}

extern "C" int dcp_game_active_image(const char* game_dir, char* out, size_t out_size) {
    const dcp::GameRoots roots = dcp::android::RootsOf(game_dir ? game_dir : "");
    const dcp::GameBuild* last = dcp::LastPreparedBuild(roots);
    if (!last) return -1;
    Copy(dcp::BuildPaths(roots, *last).image_dir.string(), out, out_size);
    return 0;
}

extern "C" int dcp_game_active_info(const char* game_dir, DcpActiveGame* out) {
    if (!out) return -1;
    std::memset(out, 0, sizeof(*out));
    const dcp::GameRoots roots = dcp::android::RootsOf(game_dir ? game_dir : "");
    const dcp::GameBuild* last = dcp::LastPreparedBuild(roots);
    if (!last) return -1;
    const dcp::GamePaths paths = dcp::BuildPaths(roots, *last);
    Copy(paths.app0.string(), out->app0, sizeof(out->app0));
    Copy(paths.image_dir.string(), out->image_dir, sizeof(out->image_dir));
    Copy(std::string(last->label) + " (" + last->region + ")", out->build_label, sizeof(out->build_label));
    Copy(last->title_id, out->title_id, sizeof(out->title_id));
    Copy(last->title_id, out->savedata_dir, sizeof(out->savedata_dir));
    out->is_target = IsTarget(*last) ? 1 : 0;

    std::ifstream sfo_file(paths.app0 / "sce_sys" / "param.sfo", std::ios::binary);
    if (sfo_file) {
        std::string sfo((std::istreambuf_iterator<char>(sfo_file)), std::istreambuf_iterator<char>());
        const std::string title = dcp::SfoString(sfo, "TITLE_ID");
        const std::string save_dir = dcp::SfoString(sfo, "INSTALL_DIR_SAVEDATA");
        if (!title.empty()) Copy(title, out->title_id, sizeof(out->title_id));
        if (!save_dir.empty()) Copy(save_dir, out->savedata_dir, sizeof(out->savedata_dir));
        else if (!title.empty()) Copy(title, out->savedata_dir, sizeof(out->savedata_dir));
    }
    return 0;
}
