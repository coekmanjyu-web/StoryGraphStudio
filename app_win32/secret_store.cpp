#include "secret_store.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#include <dpapi.h>

#include <cstdint>
#include <vector>

namespace storygraph::win32 {
namespace {

constexpr char kDpapiPrefix[] = "dpapi:";
constexpr size_t kDpapiPrefixLen = sizeof(kDpapiPrefix) - 1;
constexpr wchar_t kEntropyTag[] = L"StoryGraphStudio::v0.2::Secret";

std::string base64_encode(const uint8_t* data, size_t len) {
    static const char kTbl[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    size_t i = 0;
    while (i + 2 < len) {
        uint32_t v = (static_cast<uint32_t>(data[i]) << 16) |
                     (static_cast<uint32_t>(data[i + 1]) << 8) |
                     static_cast<uint32_t>(data[i + 2]);
        out.push_back(kTbl[(v >> 18) & 0x3F]);
        out.push_back(kTbl[(v >> 12) & 0x3F]);
        out.push_back(kTbl[(v >> 6) & 0x3F]);
        out.push_back(kTbl[v & 0x3F]);
        i += 3;
    }
    if (i < len) {
        uint32_t v = static_cast<uint32_t>(data[i]) << 16;
        if (i + 1 < len) v |= static_cast<uint32_t>(data[i + 1]) << 8;
        out.push_back(kTbl[(v >> 18) & 0x3F]);
        out.push_back(kTbl[(v >> 12) & 0x3F]);
        out.push_back((i + 1 < len) ? kTbl[(v >> 6) & 0x3F] : '=');
        out.push_back('=');
    }
    return out;
}

bool base64_decode(const std::string& b64, std::vector<uint8_t>& out) {
    auto dec_char = [](unsigned char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    out.clear();
    if (b64.empty() || (b64.size() % 4) != 0) return false;
    for (size_t i = 0; i < b64.size(); i += 4) {
        int a = dec_char(static_cast<unsigned char>(b64[i]));
        int b = dec_char(static_cast<unsigned char>(b64[i + 1]));
        if (a < 0 || b < 0) return false;
        bool pad1 = (b64[i + 2] == '=');
        bool pad2 = (b64[i + 3] == '=');
        int c = pad1 ? 0 : dec_char(static_cast<unsigned char>(b64[i + 2]));
        int d = pad2 ? 0 : dec_char(static_cast<unsigned char>(b64[i + 3]));
        if ((!pad1 && c < 0) || (!pad2 && d < 0)) return false;

        uint32_t v = (static_cast<uint32_t>(a) << 18) |
                     (static_cast<uint32_t>(b) << 12) |
                     (static_cast<uint32_t>(c) << 6) |
                     static_cast<uint32_t>(d);
        out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
        if (!pad1) out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
        if (!pad2) out.push_back(static_cast<uint8_t>(v & 0xFF));
    }
    return true;
}

DATA_BLOB make_entropy_blob() {
    DATA_BLOB b;
    b.cbData = static_cast<DWORD>(sizeof(kEntropyTag));
    b.pbData = const_cast<BYTE*>(reinterpret_cast<const BYTE*>(kEntropyTag));
    return b;
}

} // namespace

bool SecretStore::is_protected(const std::string& stored) {
    return stored.compare(0, kDpapiPrefixLen, kDpapiPrefix) == 0;
}

std::string SecretStore::protect_utf8(const std::string& plain) {
    if (plain.empty()) return "";
    DATA_BLOB in_blob{};
    in_blob.cbData = static_cast<DWORD>(plain.size());
    in_blob.pbData = const_cast<BYTE*>(reinterpret_cast<const BYTE*>(plain.data()));

    DATA_BLOB entropy = make_entropy_blob();
    DATA_BLOB out_blob{};
    if (!CryptProtectData(
            &in_blob,
            L"StoryGraphStudioSecret",
            &entropy,
            nullptr,
            nullptr,
            CRYPTPROTECT_UI_FORBIDDEN,
            &out_blob)) {
        return "";
    }

    std::string encoded = base64_encode(out_blob.pbData, out_blob.cbData);
    SecureZeroMemory(out_blob.pbData, out_blob.cbData);
    LocalFree(out_blob.pbData);
    return std::string(kDpapiPrefix) + encoded;
}

std::string SecretStore::unprotect_utf8(const std::string& stored, bool* was_plaintext) {
    if (stored.empty()) {
        if (was_plaintext) *was_plaintext = false;
        return "";
    }
    if (!is_protected(stored)) {
        if (was_plaintext) *was_plaintext = true;
        return stored;
    }
    if (was_plaintext) *was_plaintext = false;

    std::vector<uint8_t> cipher;
    if (!base64_decode(stored.substr(kDpapiPrefixLen), cipher) || cipher.empty()) {
        return "";
    }

    DATA_BLOB in_blob{};
    in_blob.cbData = static_cast<DWORD>(cipher.size());
    in_blob.pbData = cipher.data();

    DATA_BLOB entropy = make_entropy_blob();
    DATA_BLOB out_blob{};
    if (!CryptUnprotectData(
            &in_blob,
            nullptr,
            &entropy,
            nullptr,
            nullptr,
            CRYPTPROTECT_UI_FORBIDDEN,
            &out_blob)) {
        return "";
    }

    std::string plain(reinterpret_cast<const char*>(out_blob.pbData), out_blob.cbData);
    SecureZeroMemory(out_blob.pbData, out_blob.cbData);
    LocalFree(out_blob.pbData);
    return plain;
}

} // namespace storygraph::win32
