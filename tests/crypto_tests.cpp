// launcher/crypto.h on the platform's backend (crypto_win.cpp with CNG on Windows, crypto_openssl.cpp elsewhere, the
// backend the Android package links too): known answers for SHA-1, SHA-256 and HMAC-SHA-256, AES-128 ECB and CBC, and
// RSA-2048 PKCS#1 v1.5 decryption with a test-only key.
// Run: dcp-crypto-tests

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "crypto.h"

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
// Block type 1 instead of 2: refused.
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

std::vector<uint8_t> Run(dcp::crypto::AesMode mode, bool encrypt, std::vector<uint8_t> data, const uint8_t* key) {
    dcp::crypto::AesKey aes;
    uint8_t iv[16];
    for (int i = 0; i < 16; ++i) iv[i] = uint8_t(0xa0 + i);
    const bool ok = aes.Init(mode, key) && (encrypt ? aes.Encrypt(data.data(), data.size(), iv)
                                                    : aes.Decrypt(data.data(), data.size(), iv));
    return ok ? data : std::vector<uint8_t>{};
}

void Aes() {
    const std::vector<uint8_t> key = Hex("000102030405060708090a0b0c0d0e0f");
    const std::vector<uint8_t> plain = Hex("00112233445566778899aabbccddeeff");
    const std::vector<uint8_t> cipher = Hex("69c4e0d86a7b0430d8cdb78070b4c55a");
    Check(Run(dcp::crypto::AesMode::kEcb, true, plain, key.data()) == cipher, "FIPS-197 C.1 encryption");
    Check(Run(dcp::crypto::AesMode::kEcb, false, cipher, key.data()) == plain, "FIPS-197 C.1 decryption");

    // SP 800-38A F.2.1 (CBC-AES128), first two blocks.
    const std::vector<uint8_t> sp_key = Hex("2b7e151628aed2a6abf7158809cf4f3c");
    const std::vector<uint8_t> sp_plain =
        Hex("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51");
    const std::vector<uint8_t> sp_cipher =
        Hex("7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b2");
    uint8_t iv[16];
    for (int i = 0; i < 16; ++i) iv[i] = uint8_t(i);
    std::vector<uint8_t> cbc = sp_plain;
    dcp::crypto::AesKey cbc_key;
    Check(cbc_key.Init(dcp::crypto::AesMode::kCbc, sp_key.data()) && cbc_key.Encrypt(cbc.data(), cbc.size(), iv) &&
              cbc == sp_cipher,
          "SP 800-38A CBC-AES128 encryption");
    for (int i = 0; i < 16; ++i) iv[i] = uint8_t(i);
    Check(cbc_key.Decrypt(cbc.data(), cbc.size(), iv) && cbc == sp_plain, "SP 800-38A CBC-AES128 decryption");

    uint8_t round_key[16];
    for (int i = 0; i < 16; ++i) round_key[i] = uint8_t(i * 7 + 3);
    std::vector<uint8_t> data(1 << 16);
    for (size_t i = 0; i < data.size(); ++i) data[i] = uint8_t((i * 131) ^ (i >> 8));
    for (dcp::crypto::AesMode mode : {dcp::crypto::AesMode::kEcb, dcp::crypto::AesMode::kCbc}) {
        const std::string name = mode == dcp::crypto::AesMode::kEcb ? "ECB" : "CBC";
        const std::vector<uint8_t> encrypted = Run(mode, true, data, round_key);
        Check(!encrypted.empty() && encrypted != data, (name + " encrypts 64 KiB").c_str());
        Check(Run(mode, false, encrypted, round_key) == data, (name + " round trip").c_str());
    }
    // ECB is block-independent: any block count equals the matching slice of one large call.
    const std::vector<uint8_t> whole = Run(dcp::crypto::AesMode::kEcb, true, data, round_key);
    for (size_t blocks = 1; blocks <= 20; ++blocks) {
        const std::vector<uint8_t> part(data.begin() + 16, data.begin() + 16 + std::ptrdiff_t(blocks * 16));
        const std::vector<uint8_t> encrypted = Run(dcp::crypto::AesMode::kEcb, true, part, round_key);
        const std::string label = " for " + std::to_string(blocks) + " blocks";
        Check(encrypted.size() == part.size() && std::equal(encrypted.begin(), encrypted.end(), whole.begin() + 16),
              ("ECB encryption matches one large call" + label).c_str());
        Check(Run(dcp::crypto::AesMode::kEcb, false, encrypted, round_key) == part, ("ECB decryption" + label).c_str());
    }
    dcp::crypto::AesKey aes;
    uint8_t odd[15] = {};
    Check(aes.Init(dcp::crypto::AesMode::kEcb, round_key) && !aes.Decrypt(odd, sizeof(odd)), "partial blocks are refused");
    // One contract on every backend: ECB ignores an IV, CBC refuses to run without one.
    std::vector<uint8_t> with_iv = plain, without_iv = plain;
    dcp::crypto::AesKey ecb;
    uint8_t ignored[16] = {1, 2, 3};
    Check(ecb.Init(dcp::crypto::AesMode::kEcb, key.data()) && ecb.Encrypt(with_iv.data(), with_iv.size(), ignored) &&
              ecb.Encrypt(without_iv.data(), without_iv.size()) && with_iv == cipher && without_iv == cipher,
          "ECB ignores an IV");
    std::vector<uint8_t> no_iv = sp_plain;
    dcp::crypto::AesKey cbc_no_iv;
    Check(cbc_no_iv.Init(dcp::crypto::AesMode::kCbc, sp_key.data()) && !cbc_no_iv.Encrypt(no_iv.data(), no_iv.size()) &&
              !cbc_no_iv.Decrypt(no_iv.data(), no_iv.size()),
          "CBC without an IV is refused");
}

void Rsa() {
    const std::vector<uint8_t> n = Hex(kModulus), p = Hex(kPrime1), q = Hex(kPrime2), c = Hex(kCipher);
    std::vector<uint8_t> message;
    Check(dcp::crypto::RsaDecryptPkcs1(n.data(), p.data(), q.data(), c.data(), message), "RSA decrypts");
    bool expected = message.size() == 32;
    for (size_t i = 0; expected && i < message.size(); ++i) expected = message[i] == 0x40 + i;
    Check(expected, "RSA message without its padding");
    const std::vector<uint8_t> wrong = Hex(kWrongBlockType);
    Check(!dcp::crypto::RsaDecryptPkcs1(n.data(), p.data(), q.data(), wrong.data(), message), "block type 1 is refused");
}

} // namespace

int main() {
    Hashes();
    Aes();
    Rsa();
    std::printf("crypto tests: %d/%d passed\n", g_checks - g_failures, g_checks);
    return g_failures == 0 ? 0 : 1;
}
