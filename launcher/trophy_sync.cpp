#include "trophy_sync.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>

#include "net/crypto.h"
#include "trophy_content.h"

namespace dcp::trophy_sync {

std::optional<Collection> CollectionOf(const TrophyPageContent& content) {
    if (content.np_comm_id.empty()) return std::nullopt;
    Collection c;
    c.np_comm_id = content.np_comm_id;
    c.total = content.view.total > 0 ? content.view.total : kGameTrophies;
    for (const SavedUnlock& unlock : content.unlocks) c.unlocks.emplace_back(unlock.id, unlock.unix_time);
    for (const trophies::TrophyRow& row : content.view.rows) {
        const int grade = static_cast<int>(row.grade);
        if (grade >= 1 && grade <= 4) c.grades.emplace_back(row.id, grade);
    }
    return c;
}

std::string MaskHex(const std::vector<int>& ids) {
    std::string hex(32, '0');
    int digits[32] = {};
    for (const int id : ids)
        if (id >= 0 && id < kMaxTrophies) digits[31 - id / 4] |= 1 << (id % 4);
    for (int i = 0; i < 32; ++i) hex[size_t(i)] = "0123456789abcdef"[digits[i]];
    return hex;
}

std::optional<net::Json> BodyOf(const Collection& c) {
    if (c.np_comm_id.empty() || c.total < 1 || c.total > kMaxTrophies) return std::nullopt;
    std::vector<int> ids;
    net::Json times = net::Json::Array();
    std::vector<std::pair<int, int64_t>> unlocks = c.unlocks;
    std::sort(unlocks.begin(), unlocks.end());
    for (const auto& [id, at] : unlocks) {
        if (id < 0 || id >= c.total) return std::nullopt;
        ids.push_back(id);
        if (at > 0) {
            net::Json pair = net::Json::Array();
            pair.push(id);
            pair.push(at);
            times.push(std::move(pair));
        }
    }
    net::Json grades = net::Json::Array();
    std::vector<std::pair<int, int>> known = c.grades;
    std::sort(known.begin(), known.end());
    for (const auto& [id, grade] : known) {
        if (id < 0 || id >= c.total || grade < 1 || grade > 4) continue;
        net::Json pair = net::Json::Array();
        pair.push(id);
        pair.push(grade);
        grades.push(std::move(pair));
    }
    net::Json body = net::Json::Object();
    body.set("np", c.np_comm_id);
    body.set("format", kFormat);
    body.set("total", c.total);
    body.set("mask", MaskHex(ids));
    body.set("grades", std::move(grades));
    body.set("times", std::move(times));
    return body;
}

std::string Signature(const net::Json& body) {
    const std::string text = body.dump();
    const net::Digest digest = net::sha256(text.data(), text.size());
    return net::hex_encode(digest.data(), digest.size());
}

std::string ReadSent(const std::filesystem::path& user_dir, const std::string& account) {
    std::ifstream in(user_dir / kSentFile);
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream fields(line);
        std::string who, signature;
        if (fields >> who >> signature && who == account) return signature;
    }
    return {};
}

bool WriteSent(const std::filesystem::path& user_dir, const std::string& account, const std::string& signature) {
    if (account.empty() || signature.empty()) return false;
    std::ofstream out(user_dir / kSentFile, std::ios::binary | std::ios::trunc);
    out << account << ' ' << signature << '\n';
    return bool(out);
}

} // namespace dcp::trophy_sync
