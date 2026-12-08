// The launcher/crypto.h backend without a system library (crypto_portable.cpp, used by the Android package): known
// answers for SHA-1, SHA-256 and HMAC-SHA-256, AES-128 ECB and CBC through both the CPU's AES instructions (when present)
// and the software rounds, and RSA-2048 PKCS#1 v1.5 decryption with a test-only key.
// Run: dcp-crypto-portable-tests

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "crypto.h"
#include "crypto_portable.h"

namespace {

int g_checks = 0, g_failures = 0;

void Check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("  FAIL %s\n", what);
    }
}

std::vector<uint8_t> Hex(const char* text) {
    std::vector<uint8_t> out;
    for (size_t i = 0; text[i] && text[i + 1]; i += 2) {
        out.push_back(uint8_t(std::stoi(std::string(text + i, 2), nullptr, 16)));
    }
    return out;
}

template <size_t N>
bool Equals(const uint8_t (&digest)[N], const char* hex) {
    const std::vector<uint8_t> expected = Hex(hex);
    return expected.size() == N && std::memcmp(digest, expected.data(), N) == 0;
}

// A 2048-bit key made for this test only (Python, fixed seed); the cipher texts carry bytes 0x40..0x5f.
const char kModulus[] =
    "d4034afcbbf4952ba8b6961edba4c0c68ccfb4ce408f931d759b4f6b88d1344c7fc0cfae4ed6bc0931275c3f02d44570"
    "b4cf52406708ba287bb4cbc0bb45c4b377f099fe6aa67d54de3634cd0a86620d38fc1fc6876bd3c5b8b98e9bc670e709"
    "185b6d9888f8c7b811829224d7e17e127051eca87d98373bd4266bd558e04258bf927dc9a5532a729922b4447b68b1ab"
    "20e07992a038410447e34a03698c4c583b09e5a470f1c994aa586b0959da775f05987f1d636d5d161926385c9aa5500e"
    "e14abccc32fcd9a9fc7d31d502a55eb7a9bab1c4fa3911d2951ea3bbe8afeb1ad84f153a78345cfc2f60da65d698370f"
    "f53c29bbe482f02991d5d815362c7f2b";
const char kPrime1[] =
    "f589ba3aac1109f3a45cc6f1d0f28b6c94bf6c776eb5f7ae7346fd46377d3699038dafc399223e247a986648839c16eb"
    "33597dfd28873f5068f45daae95d0916e83f15ba7899a832d1bcdc4a99e3382189278704601282807bbd8a983a7aab4b"
    "e4aae6b5a35009482ef91b1f1896e9808c5afbce81a04f832fe38b16bfba2023";
const char kPrime2[] =
    "dd0be18471da00ea4b156a4121a6a1fbf0039730e05fbf7ab672c343649cffa241f62894c825fef7d6e2a37283897a88"
    "79e2830ed5cc14dfe00e6725abfcf276ccd71997756e68dd9c42bf9a36e760932936f7fd680cdb5f8f89569cdbbf275d"
    "e951d47c41c9fe6e3767dad65e9503ee592ca4536568815ed7da0b1ecf271159";
const char kCipher[] =
    "a7923e90196d65c6bf2c2f51ec3b990696d60a2f60b8bfdf20243981f681b730e858a69554f8382cf571a67ac8832142"
    "d750c43cd5e4c7c7ba15566086de35a4e96d815371b5d6d9a841900f1edd399de26ed3896d2667a813f311a23de767cf"
    "d2bb0c4ca326ad5736d4c27163ac4290779900ce76960d977328f8295d621f68601fb66070f7b98a5229181ae6d4e0e1"
    "3d75795145754d0cffee8da5900ae8ea3ccaa9a1bd6d89e40cbe763975213dc1c67ed400d51db5ae6420c50d145d8223"
    "49212583badf4ccafa4f1e29505e6919b22a8895572b57cfa62a683db4a4f2578dffca048dde99912eeb4ceda65a2da3"
    "b981e91622d3dd9906325f14fede2e3d";
// Block type 1 instead of 2: refused, as by the OpenSSL backend.
const char kWrongBlockType[] =
    "0a36bb771916034d59e0d2eb2941bbbb624b6126d98fdfbc71bbcafa360d52669d922f14d3ee891cb0a41de22ee2cd37"
    "4108602b8dcd4a094935e32c7d985eef55e77cf5fcc361b97c8d596e8fc5662ba5bbcc58581280963f3187733757b5de"
    "a3d27b05c9076f0f799c8ae4fb463a7c3c965d3d2b6f265e6deecfa4352b933c43d899b9eacdf80cdf71c04c65ed1007"
    "6f33f76a633332e2cc7095ef1a5bc205ec58ce3d5bed1b12431c54587d0fb03758dbfde9311a8d03ddee91c5947d0382"
    "f59cc77c6029b1dd9efbe5c911c1311b684b9638b7daf2c538285582023285fb1e8023e4367edc564fd12bea031e7b39"
    "b389cc7177eeec634974d1eecdd4b19f";

void Hashes() {
    uint8_t sha1[20];
    Check(dcp::crypto::Sha1(reinterpret_cast<const uint8_t*>("abc"), 3, sha1) &&
              Equals(sha1, "a9993e364706816aba3e25717850c26c9cd0d89d"),
          "SHA-1 of abc");
    const std::string a(1000, 'a');
    Check(dcp::crypto::Sha1(reinterpret_cast<const uint8_t*>(a.data()), a.size(), sha1) &&
              Equals(sha1, "291e9a6c66994949b57ba5e650361e98fc36b1ba"),
          "SHA-1 over several blocks");

    uint8_t mac[32];
    const std::vector<uint8_t> key(20, 0x0b);
    Check(dcp::crypto::HmacSha256(key.data(), key.size(), reinterpret_cast<const uint8_t*>("Hi There"), 8, mac) &&
              Equals(mac, "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"),
          "HMAC-SHA-256 (RFC 4231 case 1)");

    std::vector<uint8_t> data(100000);
    for (size_t i = 0; i < data.size(); ++i) data[i] = uint8_t(i % 251);
    dcp::crypto::Sha256Stream stream;
    for (size_t at = 0; at < data.size(); at += 777) stream.Update(data.data() + at, std::min<size_t>(777, data.size() - at));
    uint8_t streamed[32], whole[32];
    Check(stream.Finish(streamed) && Equals(streamed, "cd2df694e424bc7968cc37f47751019e5ca0cd1bdf2e479ea537c3a1c32ee1aa"), "SHA-256 in pieces");
    Check(dcp::crypto::Sha256(data.data(), data.size(), whole) && std::memcmp(whole, streamed, 32) == 0,
          "SHA-256 in one call equals in pieces");
}

std::vector<uint8_t> Run(dcp::crypto::AesMode mode, bool encrypt, std::vector<uint8_t> data, const uint8_t* key,
                         std::vector<uint8_t>* iv_after = nullptr) {
    dcp::crypto::AesKey aes;
    uint8_t iv[16];
    for (int i = 0; i < 16; ++i) iv[i] = uint8_t(0xa0 + i);
    const bool ok = aes.Init(mode, key) && (encrypt ? aes.Encrypt(data.data(), data.size(), iv)
                                                    : aes.Decrypt(data.data(), data.size(), iv));
    if (iv_after) iv_after->assign(iv, iv + 16);
    return ok ? data : std::vector<uint8_t>{};
}

void Aes() {
    const dcp::crypto::AesEngine detected = dcp::crypto::ActiveAesEngine();
    std::printf("AES engine: %s\n", dcp::crypto::AesEngineName(detected));
    Check(dcp::crypto::AesKnownAnswer(), "FIPS-197 C.1 on the detected engine");
    dcp::crypto::ForceSoftwareAes(true);
    Check(dcp::crypto::ActiveAesEngine() == dcp::crypto::AesEngine::kSoftware, "software rounds can be forced");
    Check(dcp::crypto::AesKnownAnswer(), "FIPS-197 C.1 on the software rounds");
    dcp::crypto::ForceSoftwareAes(false);

    uint8_t key[16];
    for (int i = 0; i < 16; ++i) key[i] = uint8_t(i * 7 + 3);
    std::vector<uint8_t> data(1 << 16);
    for (size_t i = 0; i < data.size(); ++i) data[i] = uint8_t((i * 131) ^ (i >> 8));
    for (dcp::crypto::AesMode mode : {dcp::crypto::AesMode::kEcb, dcp::crypto::AesMode::kCbc}) {
        const char* name = mode == dcp::crypto::AesMode::kEcb ? "ECB" : "CBC";
        std::vector<uint8_t> iv_hw, iv_sw;
        const std::vector<uint8_t> hardware = Run(mode, true, data, key, &iv_hw);
        dcp::crypto::ForceSoftwareAes(true);
        const std::vector<uint8_t> software = Run(mode, true, data, key, &iv_sw);
        const std::vector<uint8_t> back = Run(mode, false, software, key);
        dcp::crypto::ForceSoftwareAes(false);
        Check(!hardware.empty() && hardware == software, (std::string(name) + " encryption: engines agree").c_str());
        Check(back == data, (std::string(name) + " software round trip").c_str());
        Check(Run(mode, false, hardware, key) == data, (std::string(name) + " detected-engine round trip").c_str());
        if (mode == dcp::crypto::AesMode::kCbc) {
            Check(iv_hw == iv_sw && std::equal(iv_hw.begin(), iv_hw.end(), hardware.end() - 16),
                  "CBC leaves the last cipher block in the IV");
        }
    }
    // The CPU engines take eight blocks at a time: every count around the groups, the remainder blocks included.
    for (size_t blocks = 1; blocks <= 20; ++blocks) {
        const std::vector<uint8_t> part(data.begin() + 5, data.begin() + 5 + blocks * 16);
        const std::vector<uint8_t> hardware = Run(dcp::crypto::AesMode::kEcb, true, part, key);
        dcp::crypto::ForceSoftwareAes(true);
        const std::vector<uint8_t> software = Run(dcp::crypto::AesMode::kEcb, true, part, key);
        const std::vector<uint8_t> software_plain = Run(dcp::crypto::AesMode::kEcb, false, software, key);
        dcp::crypto::ForceSoftwareAes(false);
        const std::string label = " for " + std::to_string(blocks) + " blocks";
        Check(!hardware.empty() && hardware == software, ("ECB encryption: engines agree" + label).c_str());
        Check(software_plain == part, ("ECB decryption restores the data" + label).c_str());
        Check(Run(dcp::crypto::AesMode::kEcb, false, software, key) == part, ("ECB decryption on the detected engine" + label).c_str());
    }
    dcp::crypto::AesKey aes;
    uint8_t odd[15] = {};
    Check(aes.Init(dcp::crypto::AesMode::kEcb, key) && !aes.Decrypt(odd, sizeof(odd)), "partial blocks are refused");
    dcp::crypto::AesKey cbc;
    uint8_t block[16] = {};
    Check(cbc.Init(dcp::crypto::AesMode::kCbc, key) && !cbc.Decrypt(block, sizeof(block), nullptr),
          "CBC without an IV is refused");
}

void Rsa() {
    const std::vector<uint8_t> n = Hex(kModulus), p = Hex(kPrime1), q = Hex(kPrime2), c = Hex(kCipher);
    std::vector<uint8_t> message;
    Check(dcp::crypto::RsaDecryptPkcs1(n.data(), p.data(), q.data(), c.data(), message), "RSA decrypts");
    bool expected = message.size() == 32;
    for (size_t i = 0; expected && i < message.size(); ++i) expected = message[i] == 0x40 + i;
    Check(expected, "RSA message without its padding");
    Check(dcp::crypto::RsaDecryptPkcs1(n.data(), q.data(), p.data(), c.data(), message) && message.size() == 32,
          "the primes in either order");
    const std::vector<uint8_t> wrong = Hex(kWrongBlockType);
    Check(!dcp::crypto::RsaDecryptPkcs1(n.data(), p.data(), q.data(), wrong.data(), message), "block type 1 is refused");
    std::vector<uint8_t> other = n;
    other[255] ^= 2;
    Check(!dcp::crypto::RsaDecryptPkcs1(other.data(), p.data(), q.data(), c.data(), message),
          "a modulus that is not the primes' product is refused");
}

} // namespace

int main() {
    Hashes();
    Aes();
    Rsa();
    std::printf("portable crypto tests: %d/%d passed\n", g_checks - g_failures, g_checks);
    return g_failures == 0 ? 0 : 1;
}
