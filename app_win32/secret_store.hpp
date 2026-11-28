#pragma once

#include <string>

namespace storygraph::win32 {

// 使用 Windows DPAPI (CryptProtectData / CryptUnprotectData) 在当前 Windows 用户上下文加密敏感凭据。
// 密文以 "dpapi:" + Base64 落盘；对无前缀的旧版明文配置可无缝读取并自动迁移加密。
class SecretStore {
public:
    static std::string protect_utf8(const std::string& plain);
    static std::string unprotect_utf8(const std::string& stored, bool* was_plaintext = nullptr);
    static bool is_protected(const std::string& stored);
};

} // namespace storygraph::win32
