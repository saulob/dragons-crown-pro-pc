// Updater tests: semantic versions, release parsing, SHA-256, ZIP path safety, staging validation and rollback.
// Run: dcp-update-tests

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winioctl.h>
#endif

#include "updater/github_release.h"
#include "updater/install_transaction.h"
#include "updater/sha256.h"
#include "updater/third_party/miniz/miniz.h"
#include "updater/update_job.h"
#include "updater/update_paths.h"
#include "updater/update_platform.h"
#include "updater/update_zip.h"
#include "updater/url_policy.h"
#include "updater/version.h"

using namespace trg::update;

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                 \
  do {                                                              \
    ++g_checks;                                                     \
    if (!(cond)) {                                                  \
      ++g_failures;                                                 \
      std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
    }                                                               \
  } while (0)

#define CHECK_OUTCOME(job, expected, reason)                                                            \
  do {                                                                                                  \
    ++g_checks;                                                                                         \
    const InstallOutcome outcome_ = InstallFiles(job, {}, false);                                       \
    if (outcome_.status != (expected) || outcome_.error.find(reason) == std::string::npos) {            \
      ++g_failures;                                                                                     \
      std::printf("  FAIL %s:%d  expected status %d with \"%s\", got status %d: \"%s\"\n", __FILE__,    \
                  __LINE__, int(expected), reason, int(outcome_.status), outcome_.error.c_str());       \
    }                                                                                                   \
  } while (0)

class TempDir {
 public:
  TempDir() {
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    parent_ = std::filesystem::canonical(std::filesystem::temp_directory_path());
    if (PathIsWithin(parent_, DCP_SOURCE_DIR) ||
        std::any_of(parent_.begin(), parent_.end(), [](const auto& part) {
          return part == ".git" || part == ".claude";
        })) {
      throw std::runtime_error("Updater tests need a temporary directory outside the repository.");
    }
    path = parent_ / ("dcp-update-tests-" + std::to_string(now));
    if (!std::filesystem::create_directory(path)) {
      throw std::runtime_error("Cannot create a unique updater test directory.");
    }
  }
  ~TempDir() {
    std::error_code ec;
    if (path.parent_path() != parent_ || !Utf8Path(path.filename()).starts_with("dcp-update-tests-") ||
        std::filesystem::canonical(path, ec) != path || ec) {
      std::fputs("Unexpected updater test directory. Cleanup stopped.\n", stderr);
      std::abort();
    }
    std::filesystem::remove_all(path, ec);
    if (ec) {
      std::fprintf(stderr, "Cannot clean updater test directory: %s\n", Utf8Path(path).c_str());
      std::abort();
    }
  }
  std::filesystem::path path;

 private:
  std::filesystem::path parent_;
};

void WriteFile(const std::filesystem::path& path, const std::string& content) {
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  file.write(content.data(), std::streamsize(content.size()));
}

std::string ReadFile(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

std::string MakeZip(const std::vector<std::pair<std::string, std::string>>& entries) {
  mz_zip_archive archive{};
  if (mz_zip_writer_init_heap(&archive, 0, 0) == MZ_FALSE) {
    return {};
  }
  for (const auto& [name, content] : entries) {
    if (mz_zip_writer_add_mem(&archive, name.c_str(), content.data(), content.size(), MZ_BEST_COMPRESSION) ==
        MZ_FALSE) {
      mz_zip_writer_end(&archive);
      return {};
    }
  }
  void* data = nullptr;
  size_t size = 0;
  if (mz_zip_writer_finalize_heap_archive(&archive, &data, &size) == MZ_FALSE) {
    mz_zip_writer_end(&archive);
    return {};
  }
  std::string result(static_cast<const char*>(data), size);
  mz_free(data);
  mz_zip_writer_end(&archive);
  return result;
}

void TestVersions() {
  std::printf("semantic versions\n");
  const auto v060 = ParseVersion("v0.6.0");
  const auto v060_plain = ParseVersion("0.6.0");
  const auto v0610 = ParseVersion("0.6.10");
  const auto v070 = ParseVersion("0.7.0");
  const auto v100 = ParseVersion("1.0.0");
  CHECK(v060 && v060_plain && v0610 && v070 && v100);
  CHECK(*v060 == *v060_plain);
  CHECK(!(*v0610 < *v060));
  CHECK(*v060 < *v0610);
  CHECK(*v0610 < *v070);
  CHECK(*v070 < *v100);
  CHECK(v060->CoreString() == "0.6.0");
  CHECK(v100->ToString() == "1.0.0");

  const auto rc = ParseVersion("0.3.2-rc1");
  const auto rc2 = ParseVersion("0.3.2-rc.2");
  const auto rc10 = ParseVersion("0.3.2-rc.10");
  const auto stable = ParseVersion("0.3.2");
  CHECK(rc && rc2 && rc10 && stable);
  CHECK(*rc < *stable);
  CHECK(*rc2 < *rc10);
  const auto with_build = ParseVersion("0.3.2+abc");
  CHECK(with_build && with_build->build == "abc");
  CHECK(with_build && SemanticVersion::Compare(*with_build, *stable) == 0);
  CHECK(ParseVersion("0.3.2-rc1+build.5")->prerelease.size() == 1);

  CHECK(!ParseVersion("1.0"));
  CHECK(!ParseVersion("1.0.0.0"));
  CHECK(!ParseVersion("01.0.0"));
  CHECK(!ParseVersion("1.0.0-"));
  CHECK(!ParseVersion("v"));
  CHECK(ParseVersion("V0.6.1").has_value());
}

void TestReleases() {
  std::printf("release JSON\n");
  constexpr const char* kJson = R"({
    "tag_name": "v0.7.0",
    "draft": false,
    "prerelease": false,
    "html_url": "https://github.com/saulob/dragons-crown-pro-pc/releases/tag/v0.7.0",
    "assets": [
      {"name": "DragonsCrownProPC-v0.7.0-windows-x64.zip",
       "browser_download_url": "https://github.com/example/release.zip",
       "size": 123456,
       "digest": "sha256:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"},
      {"name": "DragonsCrownProPC-v0.7.0-windows-x64.zip.sha256",
       "browser_download_url": "https://github.com/example/release.zip.sha256",
       "size": 107,
       "digest": "sha256:BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB"}
    ]
  })";

  std::string error;
  const std::optional<Release> release = ParseRelease(kJson, &error);
  CHECK(release.has_value());
  CHECK(error.empty());
  if (!release) {
    return;
  }
  CHECK(release->tag == "v0.7.0");
  CHECK(release->version.CoreString() == "0.7.0");
  CHECK(IsInstallableRelease(*release));
  CHECK(release->html_url.rfind("https://", 0) == 0);
  CHECK(release->assets.size() == 2);
  const ReleaseAsset* asset = FindAsset(*release, "DragonsCrownProPC-v0.7.0-windows-x64.zip");
  CHECK(asset != nullptr);
  CHECK(asset && asset->size == 123456);
  CHECK(asset && asset->sha256() ==
                     "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
  CHECK(FindAsset(*release, "DragonsCrownProPC-v0.7.1-windows-x64.zip") == nullptr);
  CHECK(FindAsset(*release, "DragonsCrownPro-v0.7.0-windows-x64.zip") == nullptr);
  CHECK(FindAsset(*release, "DragonsCrownProPC-v0.7.0-x86_64.AppImage") == nullptr);

  const std::optional<Release> draft = ParseRelease(R"({
    "tag_name":"v0.7.1","draft":true,"prerelease":false,"assets":[]
  })");
  CHECK(draft && !IsInstallableRelease(*draft));
  const std::optional<Release> prerelease = ParseRelease(R"({
    "tag_name":"v0.7.1-rc1","draft":false,"prerelease":true,"assets":[]
  })");
  CHECK(prerelease && !IsInstallableRelease(*prerelease));
  const std::optional<Release> prerelease_tag = ParseRelease(R"({
    "tag_name":"v0.7.1-rc1","draft":false,"prerelease":false,"assets":[]
  })");
  CHECK(prerelease_tag && !IsInstallableRelease(*prerelease_tag));

  CHECK(!ParseRelease(R"({"tag_name": 42})").has_value());
  CHECK(!ParseRelease(R"({"tag_name": "not-a-version"})").has_value());
  CHECK(!ParseRelease("[]").has_value());
  CHECK(!ParseRelease("{").has_value());
  CHECK(!ParseRelease(R"({"tag_name":"v0.7.0","assets":{}})").has_value());
  CHECK(!ParseRelease(R"({"tag_name":"v0.7.0","assets":[{"name":"x"}]})").has_value());

  CHECK(ParseSha256Digest("sha256:abc") == std::nullopt);
  CHECK(ParseSha256Digest("md5:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa") == std::nullopt);
  CHECK(ParseSha256Digest("SHA256:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA") ==
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
  CHECK(ParseSha256File("ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789  "
                        "DragonsCrownProPC-v0.7.0-windows-x64.zip\n") ==
        "abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789");
  CHECK(ParseSha256File("not-a-hash  DragonsCrownProPC-v0.7.0-windows-x64.zip") == std::nullopt);
}

void TestSha256() {
  std::printf("SHA-256\n");
  CHECK(Sha256Hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  CHECK(Sha256Hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  const std::string long_text(1000000, 'a');
  CHECK(Sha256Hex(long_text) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
  CHECK(Sha256Hex("The quick brown fox jumps over the lazy dog") ==
        "d7a8fbb307d7809469ca9abcb0082e4f8d5651e46d3cdb762d02d0bf37c9e592");
  CHECK(Sha256Hex("tampered") != Sha256Hex("original"));

  TempDir temp;
  const std::filesystem::path file = temp.path / "hash.bin";
  WriteFile(file, "abc");
  std::string error;
  CHECK(Sha256FileHex(file, error) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  CHECK(error.empty());
}

void TestZipAndStaging() {
  std::printf("ZIP extraction and staging\n");
  TempDir temp;
  std::string error;

  const std::filesystem::path wrapped_archive = temp.path / "wrapped.zip";
  const std::string wrapped = MakeZip({
      {"DragonsCrownProPC-v0.7.0-windows-x64/dragons_crown_pro.exe", "launcher"},
      {"DragonsCrownProPC-v0.7.0-windows-x64/recomplauncher.json", "{}"},
      {"DragonsCrownProPC-v0.7.0-windows-x64/assets/launcher/header-art.png", "art"},
      {"DragonsCrownProPC-v0.7.0-windows-x64/licenses/THIRD-PARTY-LICENSES.txt", "license"},
  });
  CHECK(!wrapped.empty());
  WriteFile(wrapped_archive, wrapped);
  const std::filesystem::path wrapped_staging = temp.path / "wrapped-staging";
  CHECK(ExtractZip(wrapped_archive, wrapped_staging, {}, error));
  std::filesystem::path wrapped_root;
  CHECK(ResolveStagingRoot(wrapped_staging, {"dragons_crown_pro.exe"}, wrapped_root, error));
  CHECK(wrapped_root == wrapped_staging / "DragonsCrownProPC-v0.7.0-windows-x64");
  CHECK(ReadFile(wrapped_root / "dragons_crown_pro.exe") == "launcher");
  CHECK(ValidateStaging(wrapped_root, {"dragons_crown_pro.exe", "assets/launcher/header-art.png"}, error));
  CHECK(ListStagingFiles(wrapped_root, error).size() == 4);
  CHECK(ReadFile(wrapped_root / "recomplauncher.json") == "{}");

  const std::filesystem::path flat_archive = temp.path / "flat.zip";
  WriteFile(flat_archive, MakeZip({{"dragons_crown_pro.exe", "launcher"},
                                   {"recomplauncher.json", "{}"},
                                   {"assets/launcher/header-art.png", "art"},
                                   {"licenses/THIRD-PARTY-LICENSES.txt", "license"}}));
  const std::filesystem::path flat_staging = temp.path / "flat-staging";
  CHECK(ExtractZip(flat_archive, flat_staging, {}, error));
  std::filesystem::path flat_root;
  CHECK(ResolveStagingRoot(flat_staging, {"dragons_crown_pro.exe"}, flat_root, error));
  CHECK(flat_root == flat_staging);
  CHECK(ValidateStaging(flat_root, {"dragons_crown_pro.exe"}, error));

  WriteFile(flat_root / "game" / "eboot.bin", "game");
  CHECK(!ValidateStaging(flat_root, {"dragons_crown_pro.exe"}, error));
  std::filesystem::remove_all(flat_root / "game");

  WriteFile(flat_root / "dcp.ini", "settings");
  CHECK(!ValidateStaging(flat_root, {"dragons_crown_pro.exe"}, error));
  std::filesystem::remove(flat_root / "dcp.ini");

  WriteFile(flat_root / "logs" / "a.log", "log");
  CHECK(!ValidateStaging(flat_root, {"dragons_crown_pro.exe"}, error));
  std::filesystem::remove_all(flat_root / "logs");

  CHECK(!ValidateStaging(flat_root, {"missing.exe"}, error));

  const std::vector<std::string> unsafe_names = {
      "../evil",        "C:/evil",         "C:\\evil",       "\\\\server\\share", "a/../../b",
      "a\\..\\b",       "a//b",            "game/eboot.bin", "user/dcp.ini",      "user_data/settings",
      "logs/a.log",     "cache/a.spv",     "savedata/SAVE0.DAT", "CUSA10454/eboot.bin", "sce_sys/param.sfo",
      "dcp.ini",        "eboot.bin",       "param.sfo",      "game.zip",          "a/b.",
      "con",            "C:evil",           "notes.json", "RECOMPLAUNCHER.JSON",
      "recomplauncher.json/", "recomplauncher.json/file.txt", "licenses/recomplauncher.json",
      "DragonsCrownProPC-v1.6.1-windows-x64/assets/recomplauncher.json",
      "DragonsCrownProPC-v1.6.1-windows-x64/notes.json", "recompdata/notes.txt",
  };
  int rejected = 0;
  for (const std::string& name : unsafe_names) {
    const std::filesystem::path unsafe_archive = temp.path / "unsafe.zip";
    const std::string bytes = MakeZip({{name, name.ends_with('/') ? "" : "payload"}});
    CHECK(!bytes.empty());
    WriteFile(unsafe_archive, bytes);
    const std::filesystem::path unsafe_staging = temp.path / "unsafe-staging";
    std::filesystem::remove_all(unsafe_staging);
    if (!ExtractZip(unsafe_archive, unsafe_staging, {}, error)) {
      ++rejected;
    }
    CHECK(!std::filesystem::exists(temp.path / "evil"));
  }
  CHECK(rejected == int(unsafe_names.size()));
  CHECK(IsSymlinkZipEntry(0120000u << 16));
  CHECK(!IsSymlinkZipEntry(0100644u << 16));
  CHECK(!IsSymlinkZipEntry(0));

  const std::filesystem::path two_folders = temp.path / "two-folders.zip";
  WriteFile(two_folders, MakeZip({{"one/dragons_crown_pro.exe", "one"}, {"two/dragons_crown_pro.exe", "two"}}));
  const std::filesystem::path two_staging = temp.path / "two-staging";
  CHECK(ExtractZip(two_folders, two_staging, {}, error));
  std::filesystem::path two_root;
  CHECK(!ResolveStagingRoot(two_staging, {"dragons_crown_pro.exe"}, two_root, error));

  const std::filesystem::path dot_archive = temp.path / "dot.zip";
  WriteFile(dot_archive, MakeZip({{"./dragons_crown_pro.exe", "launcher"}}));
  const std::filesystem::path dot_staging = temp.path / "dot-staging";
  CHECK(ExtractZip(dot_archive, dot_staging, {}, error));
  CHECK(std::filesystem::exists(dot_staging / "dragons_crown_pro.exe"));
}

std::filesystem::path MakeJob(UpdateJob& job, const std::filesystem::path& temp, const std::string& manifest_text) {
  const std::filesystem::path install = temp / "install dir";
  const std::filesystem::path staging = temp / "staging dir";
  const std::filesystem::path backup = temp / "backup dir";
  const std::filesystem::path manifest = temp / "manifest.txt";
  std::filesystem::create_directories(install);
  std::filesystem::create_directories(staging);
  WriteFile(manifest, manifest_text);
  job = {};
  job.parent_pid = 1234;
  job.install_dir = install;
  job.staging_dir = staging;
  job.backup_dir = backup;
  job.manifest_file = manifest;
  job.restart_executable = install / "dragons_crown_pro.exe";
  job.log_file = temp / "updater.log";
  return install;
}

void TestJobs() {
  std::printf("update jobs\n");
  TempDir temp;
  UpdateJob job;
  const std::filesystem::path install = MakeJob(job, temp.path, "dragons_crown_pro.exe\n");
  WriteFile(install / "dragons_crown_pro.exe", "old launcher");
  WriteFile(job.staging_dir / "dragons_crown_pro.exe", "launcher");
  job.restart_arguments = {"--user=with space", "--launcher", ""};

  std::string error;
  const std::filesystem::path job_file = temp.path / "job.txt";
  CHECK(WriteUpdateJob(job_file, job, error));
  const std::optional<UpdateJob> read = ReadUpdateJob(job_file, error);
  CHECK(read.has_value());
  if (read) {
    CHECK(read->parent_pid == 1234);
    CHECK(read->install_dir == install);
    CHECK(read->restart_arguments == job.restart_arguments);
  }

  CHECK(ValidateInstallJob(job, error));

  UpdateJob inside = job;
  inside.staging_dir = install / "staging";
  std::filesystem::create_directories(inside.staging_dir);
  CHECK(!ValidateInstallJob(inside, error));

  UpdateJob relative = job;
  relative.manifest_file = "manifest.txt";
  CHECK(!ValidateInstallJob(relative, error));

  UpdateJob outside = job;
  outside.restart_executable = temp.path / "elsewhere.exe";
  CHECK(!ValidateInstallJob(outside, error));

  UpdateJob no_manifest = job;
  no_manifest.manifest_file = temp.path / "missing.txt";
  CHECK(!ValidateInstallJob(no_manifest, error));
}

void TestManifest() {
  std::printf("manifest validation\n");
  TempDir temp;
  UpdateJob job;
  const std::filesystem::path install = MakeJob(job, temp.path, "../evil\n");
  WriteFile(install / "dragons_crown_pro.exe", "old launcher");
  WriteFile(job.staging_dir / "dragons_crown_pro.exe", "new launcher");
  std::string error;
  InstallOutcome outcome = InstallFiles(job, {}, false);
  CHECK(outcome.status == InstallStatus::kInvalidJob);
  CHECK(ReadFile(install / "dragons_crown_pro.exe") == "old launcher");

  WriteFile(job.manifest_file, "user/dcp.ini\n");
  WriteFile(job.staging_dir / "user" / "dcp.ini", "replacement");
  outcome = InstallFiles(job, {}, false);
  CHECK(outcome.status == InstallStatus::kInvalidJob);
  CHECK(ReadFile(install / "dragons_crown_pro.exe") == "old launcher");

  WriteFile(job.manifest_file, "missing.dll\n");
  outcome = InstallFiles(job, {}, false);
  CHECK(outcome.status == InstallStatus::kInvalidJob);

  WriteFile(job.manifest_file, "");
  outcome = InstallFiles(job, {}, false);
  CHECK(outcome.status == InstallStatus::kInvalidJob);

  WriteFile(job.manifest_file, "dragons_crown_pro.exe\nrexruntime.dll\ndragons_crown_pro.exe\nrecomplauncher.json\n");
  WriteFile(job.staging_dir / "rexruntime.dll", "new runtime");
  WriteFile(job.staging_dir / "recomplauncher.json", "first manifest");
  outcome = InstallFiles(job, {}, false);
  CHECK(outcome.status == InstallStatus::kSuccess);
  CHECK(ReadFile(install / "dragons_crown_pro.exe") == "new launcher");
  CHECK(ReadFile(install / "rexruntime.dll") == "new runtime");
  CHECK(ReadFile(install / "recomplauncher.json") == "first manifest");
}

void TestSameVersionReplacement() {
  std::printf("same-version replacement\n");
  TempDir temp;
  UpdateJob job;
  const std::filesystem::path install = MakeJob(job, temp.path, "app.exe\nrelease-version.txt\n");
  job.restart_executable = install / "app.exe";
  WriteFile(install / "app.exe", "DEVELOPMENT_BUILD");
  WriteFile(install / "release-version.txt", "0.6.0");
  WriteFile(install / "user" / "dcp.ini", "player settings");
  WriteFile(install / "notes.txt", "keep me");
  WriteFile(job.staging_dir / "app.exe", "PUBLIC_RELEASE");
  WriteFile(job.staging_dir / "release-version.txt", "0.6.0");

  const InstallOutcome outcome = InstallFiles(job, {}, false);
  CHECK(outcome.status == InstallStatus::kSuccess);
  CHECK(ReadFile(install / "app.exe") == "PUBLIC_RELEASE");
  CHECK(ReadFile(install / "release-version.txt") == "0.6.0");
  CHECK(ReadFile(install / "user" / "dcp.ini") == "player settings");
  CHECK(ReadFile(install / "notes.txt") == "keep me");
}

void TestRollback(bool had_manifest) {
  std::printf("install and rollback\n");
  TempDir temp;
  UpdateJob job;
  const std::filesystem::path install = MakeJob(job, temp.path, "");
  const std::filesystem::path staging = job.staging_dir;
  const std::filesystem::path manifest = job.manifest_file;
  WriteFile(install / "dragons_crown_pro.exe", "old launcher");
  WriteFile(install / "rexruntime.dll", "old runtime");
  WriteFile(install / "user" / "dcp.ini", "player settings");
  WriteFile(install / "user" / "savedata" / "1" / "CUSA10454" / "SAVE0.DAT", "save data");
  WriteFile(install / "game" / "eboot.bin", "game files");
  WriteFile(install / "logs" / "session.log", "log");
  WriteFile(install / "cache" / "CUSA10454" / "pipeline.bin", "shader cache");
  WriteFile(install / "custom-notes.txt", "keep me");
  if (had_manifest) {
    WriteFile(install / "recomplauncher.json", "old manifest");
  }

  auto stage = [&] {
    WriteFile(staging / "dragons_crown_pro.exe", "new launcher");
    WriteFile(staging / "trg-updater.exe", "new helper");
    WriteFile(staging / "recomplauncher.json", "new manifest");
    WriteFile(staging / "rexruntime.dll", "new runtime");
    WriteFile(staging / "assets" / "new" / "data.png", "new nested file");
    WriteFile(manifest, "dragons_crown_pro.exe\nrecomplauncher.json\ntrg-updater.exe\nrexruntime.dll\nassets/new/data.png\n");
  };
  stage();

  int replacements = 0;
  InstallOptions fail;
  fail.replace = [&replacements](const std::filesystem::path& from, const std::filesystem::path& to) {
    ++replacements;
    if (replacements == 4) {
      return false;
    }
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    return !ec;
  };
  InstallOutcome failed = InstallFiles(job, fail, false);
  CHECK(failed.status == InstallStatus::kInstallFailedRolledBack);
  CHECK(ReadFile(install / "dragons_crown_pro.exe") == "old launcher");
  CHECK(!std::filesystem::exists(install / "trg-updater.exe"));
  CHECK(had_manifest ? ReadFile(install / "recomplauncher.json") == "old manifest"
                     : !std::filesystem::exists(install / "recomplauncher.json"));
  CHECK(ReadFile(install / "rexruntime.dll") == "old runtime");
  CHECK(ReadFile(install / "user" / "dcp.ini") == "player settings");
  CHECK(ReadFile(install / "user" / "savedata" / "1" / "CUSA10454" / "SAVE0.DAT") == "save data");
  CHECK(ReadFile(install / "game" / "eboot.bin") == "game files");
  CHECK(ReadFile(install / "logs" / "session.log") == "log");
  CHECK(ReadFile(install / "cache" / "CUSA10454" / "pipeline.bin") == "shader cache");
  CHECK(ReadFile(install / "custom-notes.txt") == "keep me");
  CHECK(!std::filesystem::exists(staging) && !std::filesystem::exists(job.backup_dir));

  stage();
  replacements = 0;
  const InstallOutcome success = InstallFiles(job, {}, false);
  CHECK(success.status == InstallStatus::kSuccess);
  CHECK(ReadFile(install / "dragons_crown_pro.exe") == "new launcher");
  CHECK(ReadFile(install / "trg-updater.exe") == "new helper");
  CHECK(ReadFile(install / "recomplauncher.json") == "new manifest");
  CHECK(ReadFile(install / "rexruntime.dll") == "new runtime");
  CHECK(ReadFile(install / "assets" / "new" / "data.png") == "new nested file");
  CHECK(ReadFile(install / "user" / "dcp.ini") == "player settings");
  CHECK(ReadFile(install / "user" / "savedata" / "1" / "CUSA10454" / "SAVE0.DAT") == "save data");
  CHECK(ReadFile(install / "game" / "eboot.bin") == "game files");
  CHECK(ReadFile(install / "logs" / "session.log") == "log");
  CHECK(ReadFile(install / "cache" / "CUSA10454" / "pipeline.bin") == "shader cache");
  CHECK(ReadFile(install / "custom-notes.txt") == "keep me");
  CHECK(!std::filesystem::exists(staging) && !std::filesystem::exists(job.backup_dir));
}

#ifndef _WIN32
void TestAppImageSource() {
  TempDir temp;
  const auto image = temp.path / PathFromUtf8("Original image 日本.AppImage");
  WriteFile(image, "fixture");
  const char* value = std::getenv("APPIMAGE");
  const std::string previous = value ? value : "";
  const bool was_set = value != nullptr;
  std::filesystem::path resolved;
  CHECK(unsetenv("APPIMAGE") == 0);
  CHECK(!HasOriginalAppImage(resolved));
  CHECK(setenv("APPIMAGE", image.c_str(), 1) == 0);
  CHECK(HasOriginalAppImage(resolved) && resolved == image);
  CHECK((was_set ? setenv("APPIMAGE", previous.c_str(), 1) : unsetenv("APPIMAGE")) == 0);
}
#endif

void TestPackagingNames() {
  std::printf("packaging names\n");
  const std::string config = ReadFile(std::string(DCP_UPDATER_SRC_DIR) + "/update_config.cpp");
  const std::string windows_package = ReadFile(std::string(DCP_SOURCE_DIR) + "/tools/package.ps1");
  const std::string linux_package = ReadFile(std::string(DCP_SOURCE_DIR) + "/tools/package-linux.sh");
  CHECK(config.find("https://api.github.com/repos/saulob/dragons-crown-pro-pc/releases/latest") !=
        std::string::npos);
  CHECK(config.find("DragonsCrownProPC-v\" + version.CoreString() + \"-windows-x64.zip") !=
        std::string::npos);
  CHECK(config.find("DragonsCrownProPC-v\" + version.CoreString() + \"-windows-x64.zip.sha256") !=
        std::string::npos);
  CHECK(config.find("DragonsCrownProPC-v\" + version.CoreString() + \"-x86_64.AppImage") !=
        std::string::npos);
  CHECK(config.find("DragonsCrownProPC-v\" + version.CoreString() + \"-x86_64.AppImage.sha256") !=
        std::string::npos);
  CHECK(windows_package.find("DragonsCrownProPC-v$version-windows-x64") != std::string::npos);
  CHECK(windows_package.find("trg-updater.exe") != std::string::npos);
  CHECK(windows_package.find("project\\(dragons_crown_pro_pc VERSION") != std::string::npos);
  CHECK(linux_package.find("DragonsCrownProPC-v$version-x86_64") != std::string::npos);
  CHECK(linux_package.find("project\\(dragons_crown_pro_pc VERSION") != std::string::npos);
}

void TestUrlPolicy() {
  std::printf("Update address policy\n");
  const std::vector<std::string> hosts = GitHubReleaseHosts();
  CHECK(UrlHostAllowed("https://api.github.com/repos/saulob/dragons-crown-pro-pc/releases/latest", hosts));
  CHECK(UrlHostAllowed("https://release-assets.githubusercontent.com/github-production-release-asset/1?sig=a", hosts));
  CHECK(UrlHostAllowed("https://objects.githubusercontent.com/x", hosts));
  CHECK(UrlHostAllowed("HTTPS://GitHub.com:443/saulob", hosts));
  CHECK(!UrlHostAllowed("http://github.com/saulob", hosts));
  CHECK(!UrlHostAllowed("https://example.com/github.com", hosts));
  CHECK(!UrlHostAllowed("https://github.com.example.com/x", hosts));
  CHECK(!UrlHostAllowed("https://github.com@example.com/x", hosts));
  CHECK(!UrlHostAllowed("https://github.com:8443/x", hosts));
  CHECK(!UrlHostAllowed("https://github.com\\@example.com/x", hosts));
  CHECK(!UrlHostAllowed("https://", hosts));
  CHECK(!UrlHostAllowed("https://github.com/x", {}));

  const std::string prefix = "https://github.com/saulob/dragons-crown-pro-pc/releases/download/";
  CHECK(UrlAllowed(prefix + "v1.1.0/DragonsCrownProPC-v1.1.0-windows-x64.zip", hosts, prefix));
  CHECK(UrlAllowed(prefix + "v1.1.0/DragonsCrownProPC-v1.1.0-x86_64.AppImage.sha256", hosts, prefix));
  CHECK(!UrlAllowed("https://github.com/someone/else/releases/download/v1/DragonsCrownProPC-v1-windows-x64.zip", hosts,
                    prefix));
  CHECK(!UrlAllowed("https://objects.githubusercontent.com/DragonsCrownProPC-v1.1.0-windows-x64.zip", hosts, prefix));
  CHECK(!UrlAllowed("http://github.com/saulob/dragons-crown-pro-pc/releases/download/v1.1.0/a.zip", hosts, prefix));
  CHECK(UrlAllowed("https://github.com/anything", hosts, ""));
}

void TestPaths() {
  std::printf("path safety\n");
  CHECK(IsSafeRelativePath("dragons_crown_pro.exe"));
  CHECK(IsSafeRelativePath("trg-updater.exe"));
  CHECK(IsSafeRelativePath("assets/launcher/header-art.png"));
  CHECK(IsSafeRelativePath("./dragons_crown_pro.exe"));
  CHECK(IsSafeRelativePath("DragonsCrownProPC-v0.7.0-windows-x64/dragons_crown_pro.exe"));
  CHECK(!IsSafeRelativePath("../dragons_crown_pro.exe"));
  CHECK(!IsSafeRelativePath("/absolute"));
  CHECK(!IsSafeRelativePath("C:/dragons_crown_pro.exe"));
  CHECK(!IsSafeRelativePath("\\\\server\\share"));
  CHECK(!IsSafeRelativePath("a//b"));
  CHECK(!IsSafeRelativePath("a/./../b"));
  CHECK(IsProtectedRelativePath("game/eboot.bin"));
  CHECK(IsProtectedRelativePath("game/prepared/CUSA10454/eboot.bin"));
  CHECK(IsProtectedRelativePath("user/dcp.ini"));
  CHECK(IsProtectedRelativePath("user/savedata/1/CUSA10454/SAVE0.DAT"));
  CHECK(IsProtectedRelativePath("logs/a.log"));
  CHECK(IsProtectedRelativePath("logs/dragons_crown_pro_433.dmp"));
  CHECK(IsProtectedRelativePath("logs/dragons_crown_pro_433_2.dmp"));
  CHECK(IsProtectedRelativePath("dragons_crown_pro_433.dmp"));
  CHECK(IsProtectedRelativePath("Crash.DMP"));
  CHECK(IsProtectedRelativePath("cache/CUSA10454/a.spv"));
  CHECK(IsProtectedRelativePath("user/cache/CUSA10454/pipeline.bin"));
  CHECK(IsProtectedRelativePath("content/foo"));
  CHECK(IsProtectedRelativePath("screenshots/a.png"));
  CHECK(IsProtectedRelativePath("dcp.ini"));
  CHECK(IsProtectedRelativePath("keys.json"));
  for (const char* title : {"CUSA10454", "CUSA07001", "CUSA10209", "CUSA10487"}) {
    CHECK(IsProtectedRelativePath(std::string(title) + "/readme.txt"));
  }
  CHECK(IsProtectedRelativePath("sce_sys/param.sfo"));
  CHECK(IsProtectedRelativePath("DLC/a.bin"));
  CHECK(IsProtectedRelativePath("game.pkg"));
  CHECK(!IsProtectedRelativePath("dragons_crown_pro.exe"));
  CHECK(!IsProtectedRelativePath("recomplauncher.json"));
  CHECK(IsProtectedRelativePath("assets/recomplauncher.json"));
  CHECK(!IsProtectedRelativePath("trg-updater.exe"));
  CHECK(!IsProtectedRelativePath("rexruntime.dll"));
  CHECK(!IsProtectedRelativePath("assets/launcher/header-art.png"));
  CHECK(!IsProtectedRelativePath("licenses/THIRD-PARTY-LICENSES.txt"));
}

#if defined(_WIN32)
bool SetReparsePoint(const std::filesystem::path& path, const void* buffer, size_t size) {
  const HANDLE handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    return false;
  }
  DWORD returned = 0;
  const BOOL ok = DeviceIoControl(handle, FSCTL_SET_REPARSE_POINT, const_cast<void*>(buffer), static_cast<DWORD>(size),
                                  nullptr, 0, &returned, nullptr);
  CloseHandle(handle);
  return ok != 0;
}

// A tag without the name surrogate bit, as the cloud providers' own.
bool TagAsCloud(const std::filesystem::path& path) {
  REPARSE_GUID_DATA_BUFFER cloud{};
  cloud.ReparseTag = 0x00000142;
  cloud.ReparseGuid = {0x5f1c2a70, 0x93d4, 0x4c1e, {0x8a, 0x6b, 0x21, 0x0d, 0x7e, 0x55, 0x90, 0x3c}};
  return SetReparsePoint(path, &cloud, REPARSE_GUID_DATA_BUFFER_HEADER_SIZE) &&
         (GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}
#endif

// A folder link: a junction on Windows, which needs no privilege, and a symbolic link on Linux.
bool LinkFolder(const std::filesystem::path& target, const std::filesystem::path& link) {
  std::error_code ec;
  std::filesystem::create_directories(link.parent_path(), ec);
#if defined(_WIN32)
  if (!std::filesystem::create_directory(link, ec)) {
    return false;
  }
  const std::wstring name = L"\\??\\" + target.wstring();
  const USHORT bytes = static_cast<USHORT>(name.size() * sizeof(wchar_t));
  std::vector<unsigned char> junction(8 + 8 + bytes + 4, 0);
  const DWORD mount_point = IO_REPARSE_TAG_MOUNT_POINT;
  const USHORT fields[] = {static_cast<USHORT>(junction.size() - 8), 0, 0, bytes, static_cast<USHORT>(bytes + 2), 0};
  std::memcpy(junction.data(), &mount_point, sizeof(mount_point));
  std::memcpy(junction.data() + 4, fields, sizeof(fields));
  std::memcpy(junction.data() + 16, name.data(), bytes);
  return SetReparsePoint(link, junction.data(), junction.size());
#else
  std::filesystem::create_directory_symlink(target, link, ec);
  return !ec;
#endif
}

// Removes the link alone, never what it points to.
bool RemoveFolderLink(const std::filesystem::path& link) {
#if defined(_WIN32)
  return RemoveDirectoryW(link.c_str()) != 0;
#else
  return std::filesystem::remove(link);
#endif
}

// A cloud folder's reparse points are ordinary files and folders; a link is never followed.
void TestLinksAndCloudFolders() {
  std::printf("links and cloud folders\n");
  TempDir dir;
  const std::filesystem::path install = dir.path / "install";
  const std::filesystem::path outside = dir.path / "outside";
  std::filesystem::create_directories(install / "assets");
  std::filesystem::create_directories(outside);
  WriteFile(install / "plain.txt", "plain");
  CHECK(IsRegularFile(install / "plain.txt") && !HasReparseAncestor(install / "assets/a.png", install));
#if defined(_WIN32)
  const std::filesystem::path folder = install / "cloud";
  const std::filesystem::path file = install / "cloud.txt";
  std::filesystem::create_directories(folder);
  WriteFile(file, "cloud");
  CHECK(TagAsCloud(folder) && TagAsCloud(file));
  CHECK(IsRegularFile(file));
  CHECK(!HasReparseAncestor(folder / "a.png", install) && !HasReparseAncestor(folder / "a.png", folder));
  CHECK(RemoveDirectoryW(folder.c_str()) != 0 && DeleteFileW(file.c_str()) != 0);
#endif
  const std::filesystem::path link = install / "link";
  CHECK(LinkFolder(outside, link));
  CHECK(HasReparseAncestor(link / "a.png", install));
#if defined(_WIN32)
  CHECK(HasReparseAncestor(link / "a.png", link));
#endif
  CHECK(RemoveFolderLink(link));
  CHECK(std::filesystem::is_directory(outside));
}

// Whole installs over links: nothing is written through one, wherever it is, and a refused update changes nothing.
void TestInstallNeverFollowsLinks() {
  std::printf("installs over links\n");
  const std::pair<const char*, const char*> player_files[] = {
      {"CUSA10454/eboot.bin", "usa"}, {"CUSA07001/eboot.bin", "japan"}, {"CUSA10209/eboot.bin", "asia"},
      {"CUSA10487/eboot.bin", "europe"}, {"user/dcp.ini", "settings"}, {"user/savedata/1/CUSA10454/SAVE0.DAT", "save"},
      {"user/online_integrity.dat", "marks"}, {"user/drivers/turnip.zip", "driver"}, {"game/prepared/image.json", "image"}};
  const auto stage = [](UpdateJob& job, const std::string& nested) {
    WriteFile(job.staging_dir / "dragons_crown_pro.exe", "new launcher");
    WriteFile(job.staging_dir / nested, "new nested");
    WriteFile(job.manifest_file, "dragons_crown_pro.exe\n" + nested + "\n");
  };
  const auto unchanged = [&](const std::filesystem::path& install) {
    for (const auto& [name, content] : player_files) {
      CHECK(ReadFile(install / name) == content);
    }
  };
  struct Case {
    const char* link;
    const char* file;
  };
  for (const Case& each : {Case{"assets", "assets/a.png"}, Case{"assets/one/two", "assets/one/two/three/a.png"}}) {
    TempDir temp;
    UpdateJob job;
    const std::filesystem::path install = MakeJob(job, temp.path, "");
    const std::filesystem::path outside = temp.path / "outside";
    WriteFile(outside / "a.png", "somebody else's");
    WriteFile(install / "dragons_crown_pro.exe", "old launcher");
    for (const auto& [name, content] : player_files) WriteFile(install / name, content);
    CHECK(LinkFolder(outside, install / each.link));
    stage(job, each.file);
    CHECK(InstallFiles(job, {}, false).status == InstallStatus::kInvalidJob);
    CHECK(ReadFile(install / "dragons_crown_pro.exe") == "old launcher");
    CHECK(ReadFile(outside / "a.png") == "somebody else's" && !std::filesystem::exists(outside / "three"));
    unchanged(install);
    CHECK(RemoveFolderLink(install / each.link));
  }
#if !defined(_WIN32)
  // A link to a file outside the installation is refused before anything is backed up; a link that stays inside it
  // reaches the backup, which refuses it. Neither writes through the link.
  for (const bool inside : {false, true}) {
    TempDir temp;
    UpdateJob job;
    const std::filesystem::path install = MakeJob(job, temp.path, "");
    const std::filesystem::path linked = inside ? install / "real notes.txt" : temp.path / "outside.txt";
    WriteFile(linked, "somebody else's");
    WriteFile(install / "dragons_crown_pro.exe", "old launcher");
    for (const auto& [name, content] : player_files) WriteFile(install / name, content);
    std::filesystem::create_symlink(linked, install / "notes.txt");
    stage(job, "notes.txt");
    if (inside) {
      CHECK_OUTCOME(job, InstallStatus::kBackupFailed, "unexpected file at notes.txt");
    } else {
      CHECK_OUTCOME(job, InstallStatus::kInvalidJob, "points outside the installation");
    }
    CHECK(ReadFile(install / "dragons_crown_pro.exe") == "old launcher" && ReadFile(linked) == "somebody else's");
    unchanged(install);
  }
#endif
  // A backup that cannot be written stops the update before any installed file is touched.
  {
    TempDir temp;
    UpdateJob job;
    const std::filesystem::path install = MakeJob(job, temp.path, "");
    WriteFile(install / "dragons_crown_pro.exe", "old launcher");
    WriteFile(install / "assets/a.png", "old art");
    for (const auto& [name, content] : player_files) WriteFile(install / name, content);
    WriteFile(job.backup_dir / "assets", "a file where the backup needs a folder");
    stage(job, "assets/a.png");
    CHECK_OUTCOME(job, InstallStatus::kBackupFailed, "Cannot create the update backup folder");
    CHECK(ReadFile(install / "dragons_crown_pro.exe") == "old launcher" && ReadFile(install / "assets/a.png") == "old art");
    unchanged(install);
  }
  // The player's own redirected parent folder is not the update's business, and folders the release adds are created.
  {
    TempDir temp;
    UpdateJob job;
    const std::filesystem::path real = MakeJob(job, temp.path / "real", "");
    for (const auto& [name, content] : player_files) WriteFile(real / name, content);
    WriteFile(real / "dragons_crown_pro.exe", "old launcher");
    const std::filesystem::path alias = temp.path / "alias";
    CHECK(LinkFolder(real.parent_path(), alias));
    job.install_dir = alias / real.filename();
    job.restart_executable = job.install_dir / "dragons_crown_pro.exe";
    stage(job, "assets/new/deep/a.png");
    CHECK(InstallFiles(job, {}, false).status == InstallStatus::kSuccess);
    CHECK(ReadFile(real / "dragons_crown_pro.exe") == "new launcher" && ReadFile(real / "assets/new/deep/a.png") == "new nested");
    unchanged(real);
    CHECK(RemoveFolderLink(alias));
  }
}

}  // namespace

int main() {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  TestVersions();
  TestReleases();
  TestSha256();
  TestZipAndStaging();
  TestJobs();
  TestManifest();
  TestSameVersionReplacement();
  TestRollback(true);
  TestRollback(false);
#ifndef _WIN32
  TestAppImageSource();
#endif
  TestPackagingNames();
  TestUrlPolicy();
  TestPaths();
  TestLinksAndCloudFolders();
  TestInstallNeverFollowsLinks();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
