#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include <shellapi.h>

#include "oauth_client.hpp"
#include "storygraph/json_lite.hpp"
#include "storygraph/utf8_path.hpp"

#include <cctype>
#include <ctime>
#include <iomanip>
#include <sstream>

namespace storygraph::win32 {
namespace {

std::string trim_s(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string build_html_reply(const std::string& title, const std::string& body_msg, bool success) {
    std::string color = success ? "#10b981" : "#f43f5e";
    std::ostringstream html;
    html << "<!DOCTYPE html><html lang=\"zh-CN\"><head><meta charset=\"UTF-8\">"
         << "<title>" << title << "</title>"
         << "<style>body{background:#0b0f18;color:#f1f5f9;font-family:'Microsoft YaHei UI',sans-serif;"
         << "display:flex;align-items:center;justify-content:center;height:100vh;margin:0}"
         << ".card{background:#121927;border:1px solid " << color << ";border-radius:14px;padding:28px 34px;max-width:460px;text-align:center}"
         << "h2{margin:0 0 12px;color:" << color << "}p{color:#cbd5e1;line-height:1.6;margin:0}</style></head>"
         << "<body><div class=\"card\"><h2>" << title << "</h2><p>" << body_msg << "</p></div></body></html>";
    std::string h = html.str();
    std::ostringstream resp;
    resp << "HTTP/1.1 200 OK\r\n"
         << "Content-Type: text/html; charset=utf-8\r\n"
         << "Content-Length: " << h.size() << "\r\n"
         << "Connection: close\r\n\r\n"
         << h;
    return resp.str();
}

} // namespace

std::string OAuthClient::base64url_encode(const std::vector<uint8_t>& data) {
    static constexpr char kTbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    out.reserve(((data.size() + 2) / 3) * 4);
    for (size_t i = 0; i < data.size(); i += 3) {
        uint32_t b0 = data[i];
        bool has1 = (i + 1 < data.size());
        bool has2 = (i + 2 < data.size());
        uint32_t b1 = has1 ? data[i + 1] : 0;
        uint32_t b2 = has2 ? data[i + 2] : 0;
        uint32_t triple = (b0 << 16) | (b1 << 8) | b2;

        out.push_back(kTbl[(triple >> 18) & 0x3F]);
        out.push_back(kTbl[(triple >> 12) & 0x3F]);
        if (has1) out.push_back(kTbl[(triple >> 6) & 0x3F]);
        if (has2) out.push_back(kTbl[triple & 0x3F]);
    }
    return out;
}

std::string OAuthClient::generate_code_verifier() {
    std::vector<uint8_t> buf(32, 0);
    BCryptGenRandom(nullptr, buf.data(), static_cast<ULONG>(buf.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    return base64url_encode(buf);
}

std::string OAuthClient::compute_code_challenge_s256(const std::string& verifier) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::vector<uint8_t> digest(32, 0);

    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0) {
        if (BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0) {
            BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(verifier.data())),
                           static_cast<ULONG>(verifier.size()), 0);
            BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0);
            BCryptDestroyHash(hash);
        }
        BCryptCloseAlgorithmProvider(alg, 0);
    }
    return base64url_encode(digest);
}

std::string OAuthClient::url_encode(const std::string& s) {
    std::ostringstream oss;
    oss << std::uppercase << std::hex;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            oss << static_cast<char>(c);
        } else {
            oss << '%' << std::setw(2) << std::setfill('0') << static_cast<int>(c);
        }
    }
    return oss.str();
}

std::string OAuthClient::url_decode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '+') {
            out.push_back(' ');
        } else if (s[i] == '%' && i + 2 < s.size()) {
            int hi = hex_val(s[i + 1]);
            int lo = hex_val(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
            out.push_back(s[i]);
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

std::map<std::string, std::string> OAuthClient::parse_query_params(const std::string& query) {
    std::map<std::string, std::string> kv;
    size_t start = 0;
    while (start < query.size()) {
        size_t amp = query.find('&', start);
        if (amp == std::string::npos) amp = query.size();
        std::string pair = query.substr(start, amp - start);
        size_t eq = pair.find('=');
        if (eq != std::string::npos) {
            kv[url_decode(pair.substr(0, eq))] = url_decode(pair.substr(eq + 1));
        } else if (!pair.empty()) {
            kv[url_decode(pair)] = "";
        }
        start = amp + 1;
    }
    return kv;
}

OAuthLoginResult OAuthClient::start_oauth_pkce_sync(
    const ProviderProfile& profile,
    const std::shared_ptr<std::atomic<bool>>& cancel_flag) {
    OAuthLoginResult res;

    std::string auth_endpoint = trim_s(profile.oauth_auth_url);
    std::string token_endpoint = trim_s(profile.oauth_token_url);
    std::string client_id = trim_s(profile.oauth_client_id);
    if (auth_endpoint.empty() || token_endpoint.empty() || client_id.empty()) {
        res.error_message = "请先填写完整的 OAuth Client ID、Authorization URL 与 Token URL。";
        return res;
    }

    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        res.error_message = "Winsock 初始化失败。";
        return res;
    }

    SOCKET srv = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (srv == INVALID_SOCKET) {
        WSACleanup();
        res.error_message = "创建本地 OAuth 回调监听 Socket 失败。";
        return res;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (bind(srv, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR ||
        listen(srv, 2) == SOCKET_ERROR) {
        closesocket(srv);
        WSACleanup();
        res.error_message = "绑定本地 127.0.0.1 回调端口失败。";
        return res;
    }

    int addr_len = sizeof(addr);
    getsockname(srv, reinterpret_cast<sockaddr*>(&addr), &addr_len);
    int port = ntohs(addr.sin_port);

    std::string redirect_uri = "http://127.0.0.1:" + std::to_string(port) + "/callback";
    std::string verifier = generate_code_verifier();
    std::string challenge = compute_code_challenge_s256(verifier);
    std::string state_tok = generate_code_verifier().substr(0, 24);

    std::ostringstream auth_url;
    auth_url << auth_endpoint
             << (auth_endpoint.find('?') == std::string::npos ? "?" : "&")
             << "response_type=code"
             << "&client_id=" << url_encode(client_id)
             << "&redirect_uri=" << url_encode(redirect_uri)
             << "&state=" << url_encode(state_tok)
             << "&code_challenge=" << url_encode(challenge)
             << "&code_challenge_method=S256";
    if (!trim_s(profile.oauth_scope).empty()) {
        auth_url << "&scope=" << url_encode(trim_s(profile.oauth_scope));
    }
    if (profile.provider == "gemini" || auth_endpoint.find("accounts.google.com") != std::string::npos) {
        auth_url << "&access_type=offline&prompt=consent";
    }

    ShellExecuteW(nullptr, L"open", utf8_to_wide(auth_url.str()).c_str(), nullptr, nullptr, SW_SHOWNORMAL);

    // 等待回调（最长 180 秒，每 250ms 轮询一次支持实时取消）
    std::string auth_code;
    bool got_callback = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(180);
    while (std::chrono::steady_clock::now() < deadline) {
        if (cancel_flag && cancel_flag->load()) {
            res.error_message = "已取消 OAuth 浏览器登录等待。";
            break;
        }
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(srv, &rfds);
        timeval tv{0, 250000};
        int sel = select(0, &rfds, nullptr, nullptr, &tv);
        if (sel > 0 && FD_ISSET(srv, &rfds)) {
            SOCKET cli = accept(srv, nullptr, nullptr);
            if (cli != INVALID_SOCKET) {
                char req_buf[8192]{};
                int n = recv(cli, req_buf, sizeof(req_buf) - 1, 0);
                if (n > 0) {
                    std::string req_str(req_buf, static_cast<size_t>(n));
                    size_t sp1 = req_str.find(' ');
                    size_t sp2 = (sp1 != std::string::npos) ? req_str.find(' ', sp1 + 1) : std::string::npos;
                    std::string target = (sp1 != std::string::npos && sp2 != std::string::npos)
                                             ? req_str.substr(sp1 + 1, sp2 - sp1 - 1)
                                             : "";
                    if (target.rfind("/favicon.ico", 0) == 0) {
                        std::string not_found = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
                        send(cli, not_found.data(), static_cast<int>(not_found.size()), 0);
                        closesocket(cli);
                        continue;
                    }
                    size_t qpos = target.find('?');
                    std::string query = (qpos != std::string::npos) ? target.substr(qpos + 1) : "";
                    auto params = parse_query_params(query);
                    if (params.count("error")) {
                        std::string desc = params.count("error_description") ? params["error_description"] : params["error"];
                        res.error_message = "授权被拒绝或失败：" + desc;
                        std::string html = build_html_reply("登录未完成", res.error_message, false);
                        send(cli, html.data(), static_cast<int>(html.size()), 0);
                        closesocket(cli);
                        got_callback = true;
                        break;
                    }
                    if (params.count("state") && params["state"] != state_tok) {
                        res.error_message = "OAuth state 校验不匹配。";
                        std::string html = build_html_reply("安全校验失败", res.error_message, false);
                        send(cli, html.data(), static_cast<int>(html.size()), 0);
                        closesocket(cli);
                        got_callback = true;
                        break;
                    }
                    auth_code = params["code"];
                    std::string html = build_html_reply(
                        "授权成功",
                        "StoryGraph Studio 已收到授权凭据，正在完成令牌交换。你可以关闭此浏览器标签页并回到软件。",
                        true);
                    send(cli, html.data(), static_cast<int>(html.size()), 0);
                    closesocket(cli);
                    got_callback = true;
                    break;
                }
                closesocket(cli);
            }
        }
    }

    closesocket(srv);
    WSACleanup();

    if (!got_callback) {
        if (res.error_message.empty()) res.error_message = "等待浏览器授权回调超时（180 秒）。";
        return res;
    }
    if (auth_code.empty()) {
        if (res.error_message.empty()) res.error_message = "授权回调中缺少 code 参数。";
        return res;
    }

    std::ostringstream form;
    form << "grant_type=authorization_code"
         << "&code=" << url_encode(auth_code)
         << "&redirect_uri=" << url_encode(redirect_uri)
         << "&client_id=" << url_encode(client_id)
         << "&code_verifier=" << url_encode(verifier);
    if (!trim_s(profile.oauth_client_secret).empty()) {
        form << "&client_secret=" << url_encode(trim_s(profile.oauth_client_secret));
    }

    auto http = AiClient::http_request_sync(
        "POST",
        token_endpoint,
        {{"Content-Type", "application/x-www-form-urlencoded"}},
        form.str(),
        30000);
    if (!http.ok) {
        res.error_message = "令牌交换失败：" + http.error_message;
        return res;
    }

    try {
        JsonValue tok = JsonValue::parse(http.body);
        res.access_token = tok.at_or_null("access_token").as_string();
        res.refresh_token = tok.at_or_null("refresh_token").as_string();
        int64_t exp_sec = tok.at_or_null("expires_in").as_i64(3600);
        res.expires_at = static_cast<int64_t>(std::time(nullptr)) + exp_sec;
        res.account_label = "OAuth 已登录";
        if (res.access_token.empty()) {
            res.error_message = "Token 接口未返回 access_token。";
        } else {
            res.ok = true;
        }
    } catch (const std::exception& ex) {
        res.error_message = std::string("解析 OAuth Token 响应失败：") + ex.what();
    }
    return res;
}

OAuthLoginResult OAuthClient::refresh_oauth_token_sync(const ProviderProfile& profile) {
    OAuthLoginResult res;
    std::string token_endpoint = trim_s(profile.oauth_token_url);
    std::string refresh_tok = trim_s(profile.oauth_refresh_token);
    std::string client_id = trim_s(profile.oauth_client_id);
    if (token_endpoint.empty() || refresh_tok.empty() || client_id.empty()) {
        res.error_message = "缺少刷新令牌所需的参数。";
        return res;
    }

    std::ostringstream form;
    form << "grant_type=refresh_token"
         << "&refresh_token=" << url_encode(refresh_tok)
         << "&client_id=" << url_encode(client_id);
    if (!trim_s(profile.oauth_client_secret).empty()) {
        form << "&client_secret=" << url_encode(trim_s(profile.oauth_client_secret));
    }

    auto http = AiClient::http_request_sync(
        "POST",
        token_endpoint,
        {{"Content-Type", "application/x-www-form-urlencoded"}},
        form.str(),
        30000);
    if (!http.ok) {
        res.error_message = http.error_message;
        return res;
    }
    try {
        JsonValue tok = JsonValue::parse(http.body);
        res.access_token = tok.at_or_null("access_token").as_string();
        res.refresh_token = tok.at_or_null("refresh_token").as_string(refresh_tok);
        int64_t exp_sec = tok.at_or_null("expires_in").as_i64(3600);
        res.expires_at = static_cast<int64_t>(std::time(nullptr)) + exp_sec;
        res.ok = !res.access_token.empty();
        if (!res.ok) res.error_message = "刷新接口未返回 access_token。";
    } catch (const std::exception& ex) {
        res.error_message = std::string("解析刷新响应失败：") + ex.what();
    }
    return res;
}

AccountLoginResult OAuthClient::account_password_login_sync(
    const std::string& login_url,
    const std::string& username,
    const std::string& password) {
    AccountLoginResult res;
    std::string url = trim_s(login_url);
    std::string user = trim_s(username);
    if (url.empty() || user.empty() || password.empty()) {
        res.error_message = "请填写登录接口 URL、账号与密码。";
        return res;
    }

    JsonValue body = JsonValue::object();
    body["username"] = user;
    body["email"] = user;
    body["password"] = password;

    auto http = AiClient::http_request_sync(
        "POST",
        url,
        {{"Content-Type", "application/json; charset=utf-8"}},
        body.dump(0),
        30000);
    if (!http.ok) {
        res.error_message = "登录失败：" + http.error_message;
        return res;
    }

    try {
        JsonValue j = JsonValue::parse(http.body);
        std::string tok = j.at_or_null("access_token").as_string(
            j.at_or_null("token").as_string(
                j.at_or_null("jwt").as_string()));
        if (tok.empty() && j.contains("data")) {
            const auto& d = j.at_or_null("data");
            tok = d.at_or_null("access_token").as_string(
                d.at_or_null("token").as_string(
                    d.at_or_null("key").as_string()));
        }
        if (tok.empty()) {
            res.error_message = "登录响应中未找到 token / access_token 字段。";
        } else {
            res.ok = true;
            res.token = tok;
            res.account_label = user;
        }
    } catch (const std::exception& ex) {
        res.error_message = std::string("解析登录响应失败：") + ex.what();
    }
    return res;
}

} // namespace storygraph::win32
