#pragma once

#include "ai_client.hpp"
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace storygraph::win32 {

struct OAuthLoginResult {
    bool ok = false;
    std::string access_token;
    std::string refresh_token;
    int64_t expires_at = 0;
    std::string account_label;
    std::string error_message;
};

struct AccountLoginResult {
    bool ok = false;
    std::string token;
    std::string account_label;
    std::string error_message;
};

class OAuthClient {
public:
    static OAuthLoginResult start_oauth_pkce_sync(
        const ProviderProfile& profile,
        const std::shared_ptr<std::atomic<bool>>& cancel_flag);

    static OAuthLoginResult refresh_oauth_token_sync(const ProviderProfile& profile);

    static AccountLoginResult account_password_login_sync(
        const std::string& login_url,
        const std::string& username,
        const std::string& password);

    // 密码学 PKCE 与 URL 编解码辅助（兼供自检）
    static std::string base64url_encode(const std::vector<uint8_t>& data);
    static std::string generate_code_verifier();
    static std::string compute_code_challenge_s256(const std::string& verifier);
    static std::string url_encode(const std::string& s);
    static std::string url_decode(const std::string& s);
    static std::map<std::string, std::string> parse_query_params(const std::string& query);
};

} // namespace storygraph::win32
