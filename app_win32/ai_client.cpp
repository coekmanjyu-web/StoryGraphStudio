#include "ai_client.hpp"
#include "storygraph/json_lite.hpp"
#include "storygraph/utf8_path.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <thread>

namespace storygraph::win32 {

void CancelToken::cancel() {
    cancelled.store(true);
    void* to_close = nullptr;
    {
        std::lock_guard<std::mutex> lk(handle_mu);
        to_close = active_handle;
        active_handle = nullptr;
    }
    if (to_close) {
        WinHttpCloseHandle(static_cast<HINTERNET>(to_close));
    }
}

namespace {

std::string trim_copy(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

std::string lower_copy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

bool starts_with(const std::string& s, const std::string& prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

bool ends_with(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool contains_ci(const std::string& haystack, const std::string& needle) {
    return lower_copy(haystack).find(lower_copy(needle)) != std::string::npos;
}

std::string strip_trailing_slash(std::string url) {
    url = trim_copy(url);
    while (!url.empty() && url.back() == '/') {
        url.pop_back();
    }
    return url;
}

bool is_local_url(const std::string& url) {
    std::string low = lower_copy(url);
    return starts_with(low, "http://localhost") ||
           starts_with(low, "http://127.0.0.1") ||
           starts_with(low, "https://localhost") ||
           starts_with(low, "https://127.0.0.1");
}

std::string extract_origin(const std::string& url) {
    size_t scheme_pos = url.find("://");
    if (scheme_pos == std::string::npos) return url;
    size_t slash = url.find('/', scheme_pos + 3);
    if (slash == std::string::npos) return url;
    return url.substr(0, slash);
}

std::string format_win32_error(DWORD code) {
    wchar_t* buf = nullptr;
    DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
    HMODULE hWinHttp = GetModuleHandleW(L"winhttp.dll");
    if (hWinHttp) flags |= FORMAT_MESSAGE_FROM_HMODULE;
    DWORD len = FormatMessageW(
        flags,
        hWinHttp,
        code,
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&buf),
        0,
        nullptr);
    std::string msg;
    if (len > 0 && buf) {
        msg = trim_copy(wide_to_utf8(std::wstring(buf, len)));
        LocalFree(buf);
    } else {
        msg = "WinHTTP error " + std::to_string(code);
    }
    return msg;
}

std::string extract_api_error_text(const std::string& raw, int status_code) {
    try {
        JsonValue parsed = JsonValue::parse(raw);
        if (parsed.is_object()) {
            const auto& err = parsed.at_or_null("error");
            if (err.is_object()) {
                std::string m = err.at_or_null("message").as_string();
                if (!m.empty()) return "HTTP " + std::to_string(status_code) + "：" + m;
            }
            if (err.is_string() && !err.as_string().empty()) {
                return "HTTP " + std::to_string(status_code) + "：" + err.as_string();
            }
            std::string msg = parsed.at_or_null("message").as_string();
            if (!msg.empty()) return "HTTP " + std::to_string(status_code) + "：" + msg;
        }
    } catch (...) {
    }
    return "HTTP " + std::to_string(status_code) + (raw.empty() ? "" : ("：" + raw.substr(0, 320)));
}

std::string resolve_credential(const ProviderProfile& profile, std::string& err_out) {
    if (profile.auth_mode == "oauth") {
        std::string tok = trim_copy(profile.oauth_access_token);
        if (tok.empty()) {
            err_out = "请先在「AI 设置 -> 登录与认证」中完成 OAuth 浏览器登录。";
        }
        return tok;
    }
    std::string key = trim_copy(profile.api_key);
    if (key.empty() && !is_local_url(profile.base_url)) {
        if (profile.auth_mode == "account_login") {
            err_out = "当前账号未获取访问令牌，请先在「AI 设置 -> 登录与认证」完成登录。";
        } else {
            err_out = "请先在「AI 设置」中填写 API Key（本地 Ollama 可留空）。";
        }
    }
    return key;
}

bool is_non_chat_model_id(const std::string& id) {
    std::string low = lower_copy(id);
    static const char* kSkip[] = {
        "embedding", "embed", "whisper", "tts", "dall-e", "gpt-image",
        "moderation", "aqa", "imagen", "veo", "lyria", "babbage", "davinci",
        "rerank", "sambert", "cosyvoice", "paraformer", "wanx"
    };
    for (const char* pat : kSkip) {
        if (low.find(pat) != std::string::npos) return true;
    }
    return false;
}

int thinking_budget_for_level(const std::string& level, int low_v, int med_v, int high_v, int max_v) {
    if (level == "low") return low_v;
    if (level == "medium") return med_v;
    if (level == "high") return high_v;
    if (level == "max") return max_v;
    return 0;
}

// 统一原子登记与释放当前请求的 HINTERNET，确保 Abort 与正常关闭永不双重释放
class ActiveRequestGuard {
public:
    ActiveRequestGuard(std::shared_ptr<CancelToken> token, HINTERNET h)
        : token_(std::move(token)), handle_(h) {
        if (token_ && handle_) {
            std::lock_guard<std::mutex> lk(token_->handle_mu);
            if (token_->cancelled.load()) {
                WinHttpCloseHandle(handle_);
                handle_ = nullptr;
            } else {
                token_->active_handle = handle_;
            }
        }
    }

    ~ActiveRequestGuard() {
        HINTERNET to_close = nullptr;
        if (token_) {
            std::lock_guard<std::mutex> lk(token_->handle_mu);
            if (token_->active_handle == handle_) {
                to_close = handle_;
                token_->active_handle = nullptr;
            }
        } else {
            to_close = handle_;
        }
        handle_ = nullptr;
        if (to_close) WinHttpCloseHandle(to_close);
    }

    HINTERNET get() const { return handle_; }

private:
    std::shared_ptr<CancelToken> token_;
    HINTERNET handle_ = nullptr;
};

bool is_retryable_http_status(int status) {
    return status == 408 || status == 429 || status == 500 ||
           status == 502 || status == 503 || status == 504 || status == 529;
}

bool is_retryable_winhttp_error(DWORD err) {
    return err == ERROR_WINHTTP_TIMEOUT ||
           err == ERROR_WINHTTP_NAME_NOT_RESOLVED ||
           err == ERROR_WINHTTP_CANNOT_CONNECT ||
           err == ERROR_WINHTTP_CONNECTION_ERROR ||
           err == ERROR_WINHTTP_RESEND_REQUEST;
}

int parse_retry_after_ms(const std::string& retry_after) {
    std::string s = trim_copy(retry_after);
    if (s.empty()) return 0;
    try {
        int sec = std::stoi(s);
        if (sec > 0) return std::clamp(sec * 1000, 200, 8000);
    } catch (...) {
    }
    return 0;
}

void interruptible_sleep_ms(int total_ms, const std::shared_ptr<CancelToken>& cancel_token) {
    int slept = 0;
    while (slept < total_ms) {
        if (cancel_token && cancel_token->is_cancelled()) break;
        int step = std::min(50, total_ms - slept);
        std::this_thread::sleep_for(std::chrono::milliseconds(step));
        slept += step;
    }
}

std::string query_header_utf8(HINTERNET hRequest, DWORD query_flag) {
    DWORD size = 0;
    WinHttpQueryHeaders(hRequest, query_flag, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &size, WINHTTP_NO_HEADER_INDEX);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || size == 0) return "";
    std::wstring wbuf(size / sizeof(wchar_t), L'\0');
    if (!WinHttpQueryHeaders(hRequest, query_flag, WINHTTP_HEADER_NAME_BY_INDEX, wbuf.data(), &size, WINHTTP_NO_HEADER_INDEX)) {
        return "";
    }
    while (!wbuf.empty() && wbuf.back() == L'\0') wbuf.pop_back();
    return trim_copy(wide_to_utf8(wbuf));
}

bool execute_winhttp_once(
    const std::string& method,
    const std::string& url,
    const std::vector<std::pair<std::string, std::string>>& headers,
    const std::string& body,
    int receive_timeout_ms,
    const std::shared_ptr<CancelToken>& cancel_token,
    const std::function<void(const char*, size_t)>& on_stream_chunk,
    HttpRawResponse& out,
    std::string& content_type_out,
    DWORD& winhttp_err_out) {
    out = HttpRawResponse{};
    content_type_out.clear();
    winhttp_err_out = 0;

    if (cancel_token && cancel_token->is_cancelled()) {
        out.cancelled = true;
        out.error_message = "已取消请求";
        return false;
    }

    std::string clean_url = trim_copy(url);
    if (clean_url.empty()) {
        out.error_message = "请求 URL 不能为空。";
        return false;
    }

    std::wstring wide_url = utf8_to_wide(clean_url);
    std::wstring host_buf(wide_url.size() + 1, L'\0');
    std::wstring path_buf(wide_url.size() + 1, L'\0');
    std::wstring extra_buf(wide_url.size() + 1, L'\0');

    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    uc.lpszHostName = host_buf.data();
    uc.dwHostNameLength = static_cast<DWORD>(host_buf.size());
    uc.lpszUrlPath = path_buf.data();
    uc.dwUrlPathLength = static_cast<DWORD>(path_buf.size());
    uc.lpszExtraInfo = extra_buf.data();
    uc.dwExtraInfoLength = static_cast<DWORD>(extra_buf.size());

    if (!WinHttpCrackUrl(wide_url.c_str(), static_cast<DWORD>(wide_url.size()), 0, &uc)) {
        winhttp_err_out = GetLastError();
        out.error_message = "无效 URL：" + clean_url + "（" + format_win32_error(winhttp_err_out) + "）";
        return false;
    }

    std::wstring host(uc.lpszHostName, uc.dwHostNameLength);
    std::wstring path(uc.lpszUrlPath, uc.dwUrlPathLength);
    if (uc.dwExtraInfoLength > 0) {
        path.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
    }
    if (path.empty()) path = L"/";

    HINTERNET hSession = WinHttpOpen(
        L"StoryGraphStudio/0.2",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!hSession) {
        winhttp_err_out = GetLastError();
        out.error_message = "WinHttpOpen 失败：" + format_win32_error(winhttp_err_out);
        return false;
    }

    WinHttpSetTimeouts(hSession, 15000, 15000, 30000, receive_timeout_ms);

    HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), uc.nPort, 0);
    if (!hConnect) {
        winhttp_err_out = GetLastError();
        out.error_message = "连接服务器失败：" + format_win32_error(winhttp_err_out);
        WinHttpCloseHandle(hSession);
        return false;
    }

    DWORD req_flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    std::wstring wide_method = utf8_to_wide(method);
    HINTERNET raw_req = WinHttpOpenRequest(
        hConnect,
        wide_method.c_str(),
        path.c_str(),
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        req_flags);
    if (!raw_req) {
        winhttp_err_out = GetLastError();
        out.error_message = "WinHttpOpenRequest 失败：" + format_win32_error(winhttp_err_out);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return false;
    }

    bool received_any_chunk = false;
    {
        ActiveRequestGuard req_guard(cancel_token, raw_req);
        HINTERNET hRequest = req_guard.get();
        if (!hRequest) {
            out.cancelled = true;
            out.error_message = "已取消请求";
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            return false;
        }

        std::wstring hdrs;
        for (const auto& [k, v] : headers) {
            hdrs += utf8_to_wide(k) + L": " + utf8_to_wide(v) + L"\r\n";
        }

        BOOL sent = WinHttpSendRequest(
            hRequest,
            hdrs.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : hdrs.c_str(),
            hdrs.empty() ? 0 : static_cast<DWORD>(hdrs.size()),
            body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(body.data()),
            static_cast<DWORD>(body.size()),
            static_cast<DWORD>(body.size()),
            0);

        if (!sent || !WinHttpReceiveResponse(hRequest, nullptr)) {
            winhttp_err_out = GetLastError();
            if (cancel_token && cancel_token->is_cancelled()) {
                out.cancelled = true;
                out.error_message = "已手动停止生成";
            } else {
                out.error_message = "网络请求失败：" + format_win32_error(winhttp_err_out);
            }
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            return false;
        }

        DWORD status_code = 0;
        DWORD status_size = sizeof(status_code);
        WinHttpQueryHeaders(
            hRequest,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX,
            &status_code,
            &status_size,
            WINHTTP_NO_HEADER_INDEX);
        out.status_code = static_cast<int>(status_code);
        out.retry_after = query_header_utf8(hRequest, WINHTTP_QUERY_RETRY_AFTER);
        content_type_out = lower_copy(query_header_utf8(hRequest, WINHTTP_QUERY_CONTENT_TYPE));

        const bool use_stream_cb = static_cast<bool>(on_stream_chunk) &&
                                   (out.status_code >= 200 && out.status_code < 300) &&
                                   (content_type_out.find("text/event-stream") != std::string::npos ||
                                    content_type_out.find("application/json") == std::string::npos);

        DWORD avail = 0;
        while (true) {
            if (cancel_token && cancel_token->is_cancelled()) {
                out.cancelled = true;
                break;
            }
            avail = 0;
            if (!WinHttpQueryDataAvailable(hRequest, &avail)) {
                winhttp_err_out = GetLastError();
                if (cancel_token && cancel_token->is_cancelled()) {
                    out.cancelled = true;
                } else {
                    out.error_message = "读取响应失败：" + format_win32_error(winhttp_err_out);
                }
                break;
            }
            if (avail == 0) break;

            DWORD to_read = std::min<DWORD>(avail, 8192);
            std::string chunk(to_read, '\0');
            DWORD read = 0;
            if (!WinHttpReadData(hRequest, chunk.data(), to_read, &read)) {
                winhttp_err_out = GetLastError();
                if (cancel_token && cancel_token->is_cancelled()) {
                    out.cancelled = true;
                } else {
                    out.error_message = "读取响应流失败：" + format_win32_error(winhttp_err_out);
                }
                break;
            }
            if (read == 0) break;
            if (use_stream_cb) {
                received_any_chunk = true;
                on_stream_chunk(chunk.data(), read);
            } else {
                out.body.append(chunk.data(), read);
            }
        }
    }

    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);

    if (out.cancelled) {
        out.ok = false;
        out.error_message = "已手动停止生成";
        return received_any_chunk;
    }
    if (!out.error_message.empty()) {
        out.ok = false;
        return received_any_chunk;
    }

    out.ok = (out.status_code >= 200 && out.status_code < 300);
    if (!out.ok) {
        out.error_message = extract_api_error_text(out.body, out.status_code);
    }
    return received_any_chunk;
}

void extract_gemini_usage(const JsonValue& um, TokenUsageMetrics& usage) {
    if (!um.is_object()) return;
    usage.usage_present = true;
    usage.input_tokens = um.at_or_null("promptTokenCount").as_i64(usage.input_tokens);
    usage.output_tokens = um.at_or_null("candidatesTokenCount").as_i64(usage.output_tokens);
    usage.thinking_tokens = um.at_or_null("thoughtsTokenCount").as_i64(usage.thinking_tokens);
    if (um.contains("cachedContentTokenCount")) {
        usage.cache_supported = true;
        usage.cache_read_tokens = um.at_or_null("cachedContentTokenCount").as_i64(0);
    }
}

void extract_anthropic_usage(const JsonValue& um, TokenUsageMetrics& usage) {
    if (!um.is_object()) return;
    usage.usage_present = true;
    if (um.contains("input_tokens") || um.contains("cache_read_input_tokens") ||
        um.contains("cache_creation_input_tokens")) {
        int64_t uncached = um.at_or_null("input_tokens").as_i64(0);
        int64_t cache_read = um.at_or_null("cache_read_input_tokens").as_i64(0);
        int64_t cache_write = um.at_or_null("cache_creation_input_tokens").as_i64(0);
        usage.input_tokens = uncached + cache_read + cache_write;
        if (um.contains("cache_read_input_tokens") || um.contains("cache_creation_input_tokens")) {
            usage.cache_supported = true;
            usage.cache_read_tokens = cache_read;
            usage.cache_write_tokens = cache_write;
        }
    }
    if (um.contains("output_tokens")) {
        usage.output_tokens = um.at_or_null("output_tokens").as_i64(usage.output_tokens);
    }
}

void extract_openai_usage(const std::string& provider, const JsonValue& um, TokenUsageMetrics& usage) {
    if (!um.is_object()) return;
    usage.usage_present = true;
    usage.input_tokens = um.at_or_null("prompt_tokens").as_i64(usage.input_tokens);
    usage.output_tokens = um.at_or_null("completion_tokens").as_i64(usage.output_tokens);

    const auto& cdetails = um.at_or_null("completion_tokens_details");
    if (cdetails.is_object()) {
        usage.thinking_tokens = cdetails.at_or_null("reasoning_tokens").as_i64(usage.thinking_tokens);
    }

    const auto& pdetails = um.at_or_null("prompt_tokens_details");
    if (pdetails.is_object() && pdetails.contains("cached_tokens")) {
        usage.cache_supported = true;
        usage.cache_read_tokens = pdetails.at_or_null("cached_tokens").as_i64(0);
    } else if (um.contains("prompt_cache_hit_tokens")) {
        usage.cache_supported = true;
        usage.cache_read_tokens = um.at_or_null("prompt_cache_hit_tokens").as_i64(0);
    } else if (lower_copy(provider) == "deepseek" && um.contains("prompt_cache_miss_tokens")) {
        usage.cache_supported = true;
        usage.cache_read_tokens = um.at_or_null("prompt_cache_hit_tokens").as_i64(0);
    }
}

bool extract_sse_data_payload(const std::string& line, std::string& data_out) {
    std::string trimmed = trim_copy(line);
    if (trimmed.empty() || trimmed[0] == ':') return false;
    if (!starts_with(trimmed, "data:")) return false;
    data_out = trim_copy(trimmed.substr(5));
    if (data_out.empty() || data_out == "[DONE]") return false;
    return true;
}

struct PreparedProviderRequest {
    std::string provider;
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body_json;
};

bool build_provider_request(
    const ChatCompletionRequest& req,
    bool stream,
    PreparedProviderRequest& out,
    std::string& err_out) {
    std::string base = strip_trailing_slash(req.profile.base_url);
    if (base.empty()) {
        err_out = "请先在「AI 设置」中填写 API Base URL。";
        return false;
    }
    std::string cred = resolve_credential(req.profile, err_out);
    if (!err_out.empty()) return false;

    std::string model = trim_copy(req.profile.model);
    if (model.empty()) {
        err_out = "请先选择或填写模型名称。";
        return false;
    }

    const std::string prov = lower_copy(req.profile.provider);
    const std::string tlevel = req.profile.thinking_level.empty() ? "auto" : req.profile.thinking_level;
    const auto cap = AiClient::infer_model_capability(prov, model);
    out.provider = prov;

    if (prov == "gemini") {
        std::string clean_model = starts_with(model, "models/") ? model.substr(7) : model;
        out.url = base + "/models/" + clean_model +
                  (stream ? ":streamGenerateContent?alt=sse" : ":generateContent");
        out.headers = {{"Content-Type", "application/json; charset=utf-8"}};
        if (req.profile.auth_mode == "oauth") {
            out.headers.push_back({"Authorization", "Bearer " + cred});
        } else {
            out.headers.push_back({"x-goog-api-key", cred});
        }

        std::string sys_text;
        JsonValue contents = JsonValue::array();
        std::string last_role;
        for (const auto& m : req.messages) {
            if (m.role == "system") {
                if (!sys_text.empty()) sys_text += "\n\n";
                sys_text += m.content;
                continue;
            }
            std::string g_role = (m.role == "assistant") ? "model" : "user";
            if (!contents.as_array().empty() && last_role == g_role) {
                auto& arr = contents.as_array_mut();
                auto& parts = arr.back()["parts"].as_array_mut();
                JsonValue p = JsonValue::object();
                p["text"] = m.content;
                parts.push_back(std::move(p));
            } else {
                JsonValue item = JsonValue::object();
                item["role"] = g_role;
                JsonValue parts = JsonValue::array();
                JsonValue p = JsonValue::object();
                p["text"] = m.content;
                parts.push_back(std::move(p));
                item["parts"] = std::move(parts);
                contents.push_back(std::move(item));
                last_role = g_role;
            }
        }

        JsonValue body = JsonValue::object();
        if (!sys_text.empty() || !req.cacheable_context.empty()) {
            JsonValue sys_obj = JsonValue::object();
            JsonValue sys_parts = JsonValue::array();
            if (!sys_text.empty()) {
                JsonValue sp = JsonValue::object();
                sp["text"] = sys_text;
                sys_parts.push_back(std::move(sp));
            }
            if (!req.cacheable_context.empty()) {
                JsonValue cp = JsonValue::object();
                cp["text"] = req.cacheable_context;
                sys_parts.push_back(std::move(cp));
            }
            sys_obj["parts"] = std::move(sys_parts);
            body["systemInstruction"] = std::move(sys_obj);
        }
        body["contents"] = std::move(contents);

        JsonValue gen_cfg = JsonValue::object();
        gen_cfg["temperature"] = req.profile.temperature;
        bool thinking_on = false;
        if (cap.supports_thinking && tlevel != "auto") {
            JsonValue tcfg = JsonValue::object();
            if (cap.thinking_protocol == "gemini3_level") {
                std::string lvl = "MEDIUM";
                if (tlevel == "off") lvl = "MINIMAL";
                else if (tlevel == "low") lvl = "LOW";
                else if (tlevel == "high" || tlevel == "max") lvl = "HIGH";
                tcfg["thinkingLevel"] = lvl;
                thinking_on = (tlevel != "off");
                gen_cfg["thinkingConfig"] = std::move(tcfg);
            } else if (cap.thinking_protocol == "gemini25_budget") {
                int budget = (tlevel == "off") ? 0 : thinking_budget_for_level(tlevel, 1024, 8192, 24576, 24576);
                tcfg["thinkingBudget"] = budget;
                thinking_on = (budget > 0);
                gen_cfg["thinkingConfig"] = std::move(tcfg);
            }
        } else if (cap.supports_thinking) {
            thinking_on = true;
        }
        if (req.max_output_tokens > 0) {
            gen_cfg["maxOutputTokens"] = thinking_on ? std::max(req.max_output_tokens, 512) : req.max_output_tokens;
        }
        body["generationConfig"] = std::move(gen_cfg);
        out.body_json = body.dump(0);
        return true;
    }

    if (prov == "claude") {
        out.url = ends_with(base, "/messages")
                      ? base
                      : (ends_with(base, "/v1") ? (base + "/messages") : (base + "/v1/messages"));
        out.headers = {
            {"Content-Type", "application/json; charset=utf-8"},
            {"anthropic-version", "2023-06-01"},
        };
        if (req.profile.auth_mode == "api_key") {
            out.headers.push_back({"x-api-key", cred});
        } else {
            out.headers.push_back({"Authorization", "Bearer " + cred});
        }

        std::string sys_text;
        JsonValue msgs = JsonValue::array();
        for (const auto& m : req.messages) {
            if (m.role == "system") {
                if (!sys_text.empty()) sys_text += "\n\n";
                sys_text += m.content;
                continue;
            }
            JsonValue item = JsonValue::object();
            item["role"] = (m.role == "assistant") ? "assistant" : "user";
            item["content"] = m.content;
            msgs.push_back(std::move(item));
        }

        JsonValue body = JsonValue::object();
        body["model"] = model;
        if (!sys_text.empty() || !req.cacheable_context.empty()) {
            JsonValue sys_arr = JsonValue::array();
            if (!sys_text.empty() && !req.cacheable_context.empty()) {
                JsonValue blk0 = JsonValue::object();
                blk0["type"] = "text";
                blk0["text"] = sys_text;
                sys_arr.push_back(std::move(blk0));

                JsonValue blk1 = JsonValue::object();
                blk1["type"] = "text";
                blk1["text"] = req.cacheable_context;
                JsonValue cc = JsonValue::object();
                cc["type"] = "ephemeral";
                blk1["cache_control"] = std::move(cc);
                sys_arr.push_back(std::move(blk1));
            } else {
                JsonValue blk = JsonValue::object();
                blk["type"] = "text";
                blk["text"] = !sys_text.empty() ? sys_text : req.cacheable_context;
                JsonValue cc = JsonValue::object();
                cc["type"] = "ephemeral";
                blk["cache_control"] = std::move(cc);
                sys_arr.push_back(std::move(blk));
            }
            body["system"] = std::move(sys_arr);
        }
        body["messages"] = std::move(msgs);
        if (stream) body["stream"] = true;

        int out_tokens = req.max_output_tokens > 0 ? req.max_output_tokens : 4096;
        bool enable_thinking = cap.supports_thinking &&
                               (tlevel == "low" || tlevel == "medium" || tlevel == "high" || tlevel == "max");
        if (enable_thinking) {
            int budget = thinking_budget_for_level(tlevel, 2048, 8192, 16384, 32768);
            JsonValue th = JsonValue::object();
            th["type"] = "enabled";
            th["budget_tokens"] = budget;
            body["thinking"] = std::move(th);
            // Anthropic 强制要求 max_tokens > budget_tokens，且启用 thinking 时不可传 temperature
            body["max_tokens"] = budget + std::max(64, out_tokens);
        } else {
            body["max_tokens"] = out_tokens;
            body["temperature"] = req.profile.temperature;
        }
        out.body_json = body.dump(0);
        return true;
    }

    // OpenAI 兼容协议 (DeepSeek / Qwen / OpenAI / Ollama / Custom)
    out.url = ends_with(base, "/chat/completions") ? base : (base + "/chat/completions");
    out.headers = {{"Content-Type", "application/json; charset=utf-8"}};
    if (!cred.empty()) out.headers.push_back({"Authorization", "Bearer " + cred});

    JsonValue body = JsonValue::object();
    body["model"] = model;
    if (stream) {
        body["stream"] = true;
        if (prov == "openai" || prov == "deepseek" || prov == "qwen") {
            JsonValue sopts = JsonValue::object();
            sopts["include_usage"] = true;
            body["stream_options"] = std::move(sopts);
        }
    }

    std::string combined_sys;
    std::vector<ChatMessage> non_sys;
    for (const auto& m : req.messages) {
        if (m.role == "system") {
            if (!combined_sys.empty()) combined_sys += "\n\n";
            combined_sys += m.content;
        } else {
            non_sys.push_back(m);
        }
    }
    if (!req.cacheable_context.empty()) {
        if (!combined_sys.empty()) combined_sys += "\n\n";
        combined_sys += req.cacheable_context;
    }

    JsonValue msgs = JsonValue::array();
    if (!combined_sys.empty()) {
        JsonValue item = JsonValue::object();
        item["role"] = "system";
        item["content"] = combined_sys;
        msgs.push_back(std::move(item));
    }
    for (const auto& m : non_sys) {
        JsonValue item = JsonValue::object();
        item["role"] = m.role;
        item["content"] = m.content;
        msgs.push_back(std::move(item));
    }
    body["messages"] = std::move(msgs);

    bool deepseek_thinking_active =
        (cap.thinking_protocol == "deepseek_reasoner") ||
        (cap.thinking_protocol == "deepseek_thinking" && tlevel != "off");
    bool omit_temperature = deepseek_thinking_active ||
                            (cap.thinking_protocol == "openai_effort" &&
                             (starts_with(lower_copy(model), "o1") ||
                              starts_with(lower_copy(model), "o3") ||
                              starts_with(lower_copy(model), "o4")));
    if (!omit_temperature) {
        body["temperature"] = req.profile.temperature;
    }

    if (req.max_output_tokens > 0) {
        if (cap.thinking_protocol == "openai_effort") {
            body["max_completion_tokens"] = std::max(req.max_output_tokens, 256);
        } else if (deepseek_thinking_active) {
            body["max_tokens"] = std::max(req.max_output_tokens, 512);
        } else {
            body["max_tokens"] = req.max_output_tokens;
        }
    }

    if (cap.supports_thinking && tlevel != "auto") {
        if (cap.thinking_protocol == "qwen_thinking") {
            if (tlevel == "off") {
                body["enable_thinking"] = false;
            } else {
                body["enable_thinking"] = true;
                body["thinking_budget"] = thinking_budget_for_level(tlevel, 2048, 8192, 24576, 24576);
            }
        } else if (cap.thinking_protocol == "openai_effort") {
            if (tlevel == "low" || tlevel == "medium" || tlevel == "high") {
                body["reasoning_effort"] = tlevel;
            } else if (tlevel == "max") {
                body["reasoning_effort"] = "high";
            }
        } else if (cap.thinking_protocol == "deepseek_thinking") {
            JsonValue th = JsonValue::object();
            if (tlevel == "off") {
                th["type"] = "disabled";
                body["thinking"] = std::move(th);
            } else {
                th["type"] = "enabled";
                body["thinking"] = std::move(th);
                if (tlevel == "low" || tlevel == "high" || tlevel == "max") {
                    body["reasoning_effort"] = tlevel;
                } else if (tlevel == "medium") {
                    body["reasoning_effort"] = "high";
                }
            }
        } else if (cap.thinking_protocol == "deepseek_reasoner") {
            if (tlevel == "low" || tlevel == "high" || tlevel == "max") {
                body["reasoning_effort"] = tlevel;
            } else if (tlevel == "medium") {
                body["reasoning_effort"] = "high";
            }
        }
    }

    out.body_json = body.dump(0);
    return true;
}

} // namespace

ProviderProfile ProviderProfile::default_for(const std::string& provider) {
    ProviderProfile p;
    p.provider = provider.empty() ? "deepseek" : provider;
    if (p.provider == "gemini") {
        p.base_url = "https://generativelanguage.googleapis.com/v1beta";
        p.model = "gemini-2.5-flash";
        p.oauth_auth_url = "https://accounts.google.com/o/oauth2/v2/auth";
        p.oauth_token_url = "https://oauth2.googleapis.com/token";
        p.oauth_scope = "https://www.googleapis.com/auth/generative-language.retriever openid email";
    } else if (p.provider == "claude") {
        p.base_url = "https://api.anthropic.com/v1";
        p.model = "claude-sonnet-4-5";
    } else if (p.provider == "qwen") {
        p.base_url = "https://dashscope.aliyuncs.com/compatible-mode/v1";
        p.model = "qwen-plus";
    } else if (p.provider == "openai") {
        p.base_url = "https://api.openai.com/v1";
        p.model = "gpt-4o";
    } else if (p.provider == "ollama") {
        p.base_url = "http://localhost:11434/v1";
        p.model = "qwen2.5:14b";
    } else if (p.provider == "doubao_web") {
        p.base_url = "https://www.doubao.com/chat/";
        p.auth_mode = "web_browser";
        p.model = "doubao-web";
        p.thinking_level = "auto";
        p.max_context_tokens = 12000;
    } else if (p.provider == "custom") {
        p.base_url = "";
        p.model = "";
    } else {
        p.provider = "deepseek";
        p.base_url = "https://api.deepseek.com/v1";
        p.model = "deepseek-flash";
    }
    return p;
}

std::string AiClient::build_request_body_json(const ChatCompletionRequest& req, bool stream) {
    PreparedProviderRequest built;
    std::string err;
    if (!build_provider_request(req, stream, built, err)) {
        return "";
    }
    return built.body_json;
}

HttpRawResponse AiClient::http_request_sync(
    const std::string& method,
    const std::string& full_url,
    const std::vector<std::pair<std::string, std::string>>& headers,
    const std::string& body,
    int receive_timeout_ms,
    const std::shared_ptr<CancelToken>& cancel_token) {
    static constexpr int kBackoffMs[2] = {800, 2000};
    HttpRawResponse last;
    for (int attempt = 0; attempt < 3; ++attempt) {
        std::string ct;
        DWORD win_err = 0;
        execute_winhttp_once(
            method, full_url, headers, body, receive_timeout_ms,
            cancel_token, nullptr, last, ct, win_err);
        if (last.ok || last.cancelled) return last;

        bool can_retry = (attempt < 2) &&
                         (is_retryable_http_status(last.status_code) || is_retryable_winhttp_error(win_err));
        if (!can_retry) return last;

        int wait_ms = std::max(kBackoffMs[attempt], parse_retry_after_ms(last.retry_after));
        interruptible_sleep_ms(wait_ms, cancel_token);
        if (cancel_token && cancel_token->is_cancelled()) {
            last.cancelled = true;
            last.error_message = "已手动停止生成";
            return last;
        }
    }
    return last;
}

ModelCapabilityInfo AiClient::infer_model_capability(
    const std::string& provider,
    const std::string& model_id,
    int live_thinking_hint,
    int context_window,
    const std::string& display_name) {
    ModelCapabilityInfo info;
    info.id = model_id;
    info.display_name = display_name.empty() ? model_id : display_name;
    info.provider = provider;
    info.context_window = context_window;

    std::string low = lower_copy(model_id);
    std::string prov = lower_copy(provider);

    if (prov == "doubao_web") {
        if (info.id.empty()) info.id = "doubao-web";
        info.display_name = "豆包网页版（内置浏览器直连）";
        info.supports_thinking = false;
        info.thinking_protocol = "none";
        info.supports_cache = false;
        info.context_window = context_window > 0 ? context_window : 64000;
        info.live_detected = true;
        return info;
    }

    if (prov == "gemini") {
        info.supports_cache = true;
        if (contains_ci(low, "gemini-3")) {
            info.supports_thinking = true;
            info.thinking_protocol = "gemini3_level";
            info.thinking_levels.push_back({"auto", "自动"});
            if (contains_ci(low, "flash")) {
                info.thinking_levels.push_back({"off", "极低 (MINIMAL)"});
            }
            info.thinking_levels.push_back({"low", "低 (LOW)"});
            info.thinking_levels.push_back({"medium", "中 (MEDIUM)"});
            info.thinking_levels.push_back({"high", "高 (HIGH)"});
        } else if (contains_ci(low, "gemini-2.5") || live_thinking_hint == 1) {
            info.supports_thinking = true;
            info.thinking_protocol = "gemini25_budget";
            info.thinking_levels.push_back({"auto", "自动 (动态)"});
            if (!contains_ci(low, "2.5-pro")) {
                info.thinking_levels.push_back({"off", "关闭 (0)"});
            }
            info.thinking_levels.push_back({"low", "低 (1024)"});
            info.thinking_levels.push_back({"medium", "中 (8192)"});
            info.thinking_levels.push_back({"high", "高 (24576)"});
        } else if (contains_ci(low, "thinking")) {
            info.supports_thinking = true;
            info.thinking_protocol = "none";
            info.thinking_levels.push_back({"auto", "内置思考"});
        }
    } else if (prov == "claude") {
        info.supports_cache = true;
        if (contains_ci(low, "claude-3-7") || contains_ci(low, "claude-4") ||
            contains_ci(low, "sonnet-4") || contains_ci(low, "opus-4") || contains_ci(low, "haiku-4")) {
            info.supports_thinking = true;
            info.thinking_protocol = "claude_thinking";
            info.thinking_levels = {
                {"off", "关闭"},
                {"auto", "自动 / 按需"},
                {"low", "低 (2048)"},
                {"medium", "中 (8192)"},
                {"high", "高 (16384)"},
                {"max", "极高 (32768)"},
            };
        }
    } else if (prov == "qwen") {
        info.supports_cache = true;
        if (contains_ci(low, "qwq") || contains_ci(low, "-thinking")) {
            info.supports_thinking = true;
            info.thinking_protocol = "qwen_thinking";
            info.thinking_levels = {
                {"auto", "内置思考"},
                {"low", "低 (2048)"},
                {"medium", "中 (8192)"},
                {"high", "高 (24576)"},
            };
        } else if (contains_ci(low, "qwen3") || contains_ci(low, "qwen-plus") ||
                   contains_ci(low, "qwen-max") || contains_ci(low, "qwen-turbo") ||
                   contains_ci(low, "qwen-flash")) {
            info.supports_thinking = true;
            info.thinking_protocol = "qwen_thinking";
            info.thinking_levels = {
                {"auto", "自动"},
                {"off", "关闭"},
                {"low", "低 (2048)"},
                {"medium", "中 (8192)"},
                {"high", "高 (24576)"},
            };
        }
    } else if (prov == "openai") {
        info.supports_cache = true;
        if (starts_with(low, "o1") || starts_with(low, "o3") || starts_with(low, "o4") ||
            contains_ci(low, "gpt-5")) {
            info.supports_thinking = true;
            info.thinking_protocol = "openai_effort";
            info.thinking_levels = {
                {"auto", "默认"},
                {"low", "低 (low)"},
                {"medium", "中 (medium)"},
                {"high", "高 (high)"},
            };
        }
    } else if (prov == "deepseek") {
        info.supports_cache = true;
        info.supports_thinking = true;
        if (contains_ci(low, "reasoner") || contains_ci(low, "r1")) {
            info.thinking_protocol = "deepseek_reasoner";
            info.thinking_levels = {
                {"auto", "自动 (默认高)"},
                {"low", "低 (low)"},
                {"high", "高 (high)"},
                {"max", "极高 (max)"},
            };
        } else {
            // deepseek-flash / deepseek-v4-pro / deepseek-chat 等均通过 thinking + reasoning_effort 控制思考等级
            info.thinking_protocol = "deepseek_thinking";
            info.thinking_levels = {
                {"auto", "自动 (默认高)"},
                {"off", "关闭 (不思考)"},
                {"low", "低 (low)"},
                {"high", "高 (high)"},
                {"max", "极高 (max)"},
            };
        }
    } else {
        if (contains_ci(low, "r1") || contains_ci(low, "qwq") || contains_ci(low, "qwen3") ||
            contains_ci(low, "thinking") || contains_ci(low, "reasoner") || contains_ci(low, "gpt-oss")) {
            info.supports_thinking = true;
            info.thinking_protocol = "none";
            info.thinking_levels = {
                {"auto", "默认思考"},
                {"low", "低"},
                {"medium", "中"},
                {"high", "高"},
            };
        }
    }
    return info;
}

ModelListResult AiClient::parse_gemini_models_json(const std::string& raw) {
    ModelListResult res;
    try {
        JsonValue doc = JsonValue::parse(raw);
        for (const auto& m : doc.at_or_null("models").as_array()) {
            std::string full_name = m.at_or_null("name").as_string();
            std::string id = starts_with(full_name, "models/") ? full_name.substr(7) : full_name;
            if (id.empty() || is_non_chat_model_id(id)) continue;

            bool supports_gen = false;
            const auto& methods = m.at_or_null("supportedGenerationMethods").as_array();
            if (methods.empty()) {
                supports_gen = true;
            } else {
                for (const auto& gm : methods) {
                    if (gm.as_string() == "generateContent") {
                        supports_gen = true;
                        break;
                    }
                }
            }
            if (!supports_gen) continue;

            int live_think = -1;
            if (m.contains("thinking")) {
                live_think = m.at_or_null("thinking").as_bool(false) ? 1 : 0;
            }
            int ctx = m.at_or_null("inputTokenLimit").as_int(0);
            std::string dname = m.at_or_null("displayName").as_string(id);

            auto cap = infer_model_capability("gemini", id, live_think, ctx, dname);
            cap.live_detected = true;
            res.models.push_back(std::move(cap));
        }
        res.ok = true;
    } catch (const std::exception& ex) {
        res.error_message = std::string("解析 Gemini 模型列表失败：") + ex.what();
    }
    return res;
}

ModelListResult AiClient::parse_anthropic_models_json(const std::string& raw) {
    ModelListResult res;
    try {
        JsonValue doc = JsonValue::parse(raw);
        for (const auto& m : doc.at_or_null("data").as_array()) {
            std::string id = m.at_or_null("id").as_string();
            if (id.empty()) continue;
            std::string dname = m.at_or_null("display_name").as_string(id);
            int ctx = m.at_or_null("max_input_tokens").as_int(200000);
            auto cap = infer_model_capability("claude", id, -1, ctx, dname);
            cap.live_detected = true;
            res.models.push_back(std::move(cap));
        }
        res.ok = true;
    } catch (const std::exception& ex) {
        res.error_message = std::string("解析 Claude 模型列表失败：") + ex.what();
    }
    return res;
}

ModelListResult AiClient::parse_openai_models_json(const std::string& provider, const std::string& raw) {
    ModelListResult res;
    try {
        JsonValue doc = JsonValue::parse(raw);
        for (const auto& m : doc.at_or_null("data").as_array()) {
            std::string id = m.at_or_null("id").as_string();
            if (id.empty() || is_non_chat_model_id(id)) continue;
            int ctx = m.at_or_null("context_length").as_int(m.at_or_null("max_context_length").as_int(0));
            auto cap = infer_model_capability(provider, id, -1, ctx, id);
            cap.live_detected = true;
            res.models.push_back(std::move(cap));
        }
        std::sort(res.models.begin(), res.models.end(), [](const ModelCapabilityInfo& a, const ModelCapabilityInfo& b) {
            return a.id < b.id;
        });
        res.ok = true;
    } catch (const std::exception& ex) {
        res.error_message = std::string("解析模型列表 JSON 失败：") + ex.what();
    }
    return res;
}

ModelListResult AiClient::parse_ollama_tags_json(const std::string& raw) {
    ModelListResult res;
    try {
        JsonValue doc = JsonValue::parse(raw);
        for (const auto& m : doc.at_or_null("models").as_array()) {
            std::string id = m.at_or_null("name").as_string(m.at_or_null("model").as_string());
            if (id.empty()) continue;
            auto cap = infer_model_capability("ollama", id, -1, 0, id);
            cap.live_detected = true;
            res.models.push_back(std::move(cap));
        }
        res.ok = true;
    } catch (const std::exception& ex) {
        res.error_message = std::string("解析 Ollama 模型标签失败：") + ex.what();
    }
    return res;
}

ChatCompletionResult AiClient::parse_gemini_generate_response(const std::string& raw) {
    ChatCompletionResult res;
    try {
        JsonValue doc = JsonValue::parse(raw);
        const auto& cands = doc.at_or_null("candidates").as_array();
        if (cands.empty()) {
            std::string block_reason = doc.at_or_null("promptFeedback").at_or_null("blockReason").as_string();
            res.error_message = block_reason.empty()
                                    ? "Gemini 未返回候选结果。"
                                    : ("Gemini 内容被拦截：" + block_reason);
            return res;
        }
        const auto& parts = cands[0].at_or_null("content").at_or_null("parts").as_array();
        for (const auto& part : parts) {
            std::string text = part.at_or_null("text").as_string();
            if (text.empty()) continue;
            if (part.at_or_null("thought").as_bool(false)) {
                if (!res.reasoning_content.empty()) res.reasoning_content += "\n";
                res.reasoning_content += text;
            } else {
                res.content += text;
            }
        }
        extract_gemini_usage(doc.at_or_null("usageMetadata"), res.usage);
        res.ok = true;
    } catch (const std::exception& ex) {
        res.error_message = std::string("解析 Gemini 响应失败：") + ex.what();
    }
    return res;
}

ChatCompletionResult AiClient::parse_anthropic_message_response(const std::string& raw) {
    ChatCompletionResult res;
    try {
        JsonValue doc = JsonValue::parse(raw);
        for (const auto& blk : doc.at_or_null("content").as_array()) {
            std::string type = blk.at_or_null("type").as_string();
            if (type == "thinking") {
                std::string th = blk.at_or_null("thinking").as_string();
                if (!th.empty()) {
                    if (!res.reasoning_content.empty()) res.reasoning_content += "\n";
                    res.reasoning_content += th;
                }
            } else if (type == "text") {
                res.content += blk.at_or_null("text").as_string();
            }
        }
        extract_anthropic_usage(doc.at_or_null("usage"), res.usage);
        res.ok = true;
    } catch (const std::exception& ex) {
        res.error_message = std::string("解析 Claude 响应失败：") + ex.what();
    }
    return res;
}

ChatCompletionResult AiClient::parse_openai_compatible_response(const std::string& provider, const std::string& raw) {
    ChatCompletionResult res;
    try {
        JsonValue doc = JsonValue::parse(raw);
        const auto& choices = doc.at_or_null("choices").as_array();
        if (choices.empty()) {
            res.error_message = "API 返回中缺少 choices 字段：" + raw.substr(0, 260);
            return res;
        }
        const auto& msg = choices[0].at_or_null("message");
        res.content = msg.at_or_null("content").as_string();
        res.reasoning_content = msg.at_or_null("reasoning_content").as_string(
            msg.at_or_null("reasoning").as_string());
        extract_openai_usage(provider, doc.at_or_null("usage"), res.usage);
        res.ok = true;
    } catch (const std::exception& ex) {
        res.error_message = std::string("解析 API 返回 JSON 失败：") + ex.what();
    }
    return res;
}

bool AiClient::consume_openai_sse_line(
    const std::string& provider,
    const std::string& line,
    ChatCompletionResult& acc,
    StreamDelta& out_delta) {
    out_delta = StreamDelta{};
    std::string payload;
    if (!extract_sse_data_payload(line, payload)) return false;

    try {
        JsonValue doc = JsonValue::parse(payload);
        if (doc.contains("error") && doc.at_or_null("error").is_object()) {
            std::string m = doc.at_or_null("error").at_or_null("message").as_string("OpenAI 兼容流式接口返回错误");
            acc.error_message = m;
            return false;
        }
        const auto& choices = doc.at_or_null("choices").as_array();
        if (!choices.empty()) {
            const auto& c0 = choices[0];
            const auto& delta = c0.at_or_null("delta");
            if (delta.is_object()) {
                if (delta.contains("reasoning_content") && delta.at_or_null("reasoning_content").is_string()) {
                    out_delta.reasoning_delta = delta.at_or_null("reasoning_content").as_string();
                } else if (delta.contains("reasoning") && delta.at_or_null("reasoning").is_string()) {
                    out_delta.reasoning_delta = delta.at_or_null("reasoning").as_string();
                }
                if (delta.contains("content") && delta.at_or_null("content").is_string()) {
                    out_delta.text_delta = delta.at_or_null("content").as_string();
                }
            } else if (c0.at_or_null("message").is_object() && acc.content.empty()) {
                const auto& msg = c0.at_or_null("message");
                out_delta.reasoning_delta = msg.at_or_null("reasoning_content").as_string(
                    msg.at_or_null("reasoning").as_string());
                out_delta.text_delta = msg.at_or_null("content").as_string();
            }
            if (!out_delta.reasoning_delta.empty()) acc.reasoning_content += out_delta.reasoning_delta;
            if (!out_delta.text_delta.empty()) acc.content += out_delta.text_delta;
        }
        if (doc.contains("usage") && doc.at_or_null("usage").is_object()) {
            extract_openai_usage(provider, doc.at_or_null("usage"), acc.usage);
        }
        return true;
    } catch (...) {
        return false;
    }
}

bool AiClient::consume_anthropic_sse_line(
    const std::string& line,
    ChatCompletionResult& acc,
    StreamDelta& out_delta) {
    out_delta = StreamDelta{};
    std::string payload;
    if (!extract_sse_data_payload(line, payload)) return false;

    try {
        JsonValue doc = JsonValue::parse(payload);
        std::string etype = doc.at_or_null("type").as_string();
        if (etype == "error") {
            acc.error_message = doc.at_or_null("error").at_or_null("message").as_string("Claude 流式接口返回错误");
            return false;
        }
        if (etype == "message_start") {
            extract_anthropic_usage(doc.at_or_null("message").at_or_null("usage"), acc.usage);
            return true;
        }
        if (etype == "content_block_delta") {
            const auto& delta = doc.at_or_null("delta");
            std::string dtype = delta.at_or_null("type").as_string();
            if (dtype == "thinking_delta") {
                out_delta.reasoning_delta = delta.at_or_null("thinking").as_string();
                acc.reasoning_content += out_delta.reasoning_delta;
            } else if (dtype == "text_delta") {
                out_delta.text_delta = delta.at_or_null("text").as_string();
                acc.content += out_delta.text_delta;
            }
            return true;
        }
        if (etype == "message_delta") {
            extract_anthropic_usage(doc.at_or_null("usage"), acc.usage);
            return true;
        }
        return etype == "content_block_start" || etype == "content_block_stop" ||
               etype == "message_stop" || etype == "ping";
    } catch (...) {
        return false;
    }
}

bool AiClient::consume_gemini_sse_line(
    const std::string& line,
    ChatCompletionResult& acc,
    StreamDelta& out_delta) {
    out_delta = StreamDelta{};
    std::string payload;
    if (!extract_sse_data_payload(line, payload)) return false;

    try {
        JsonValue doc = JsonValue::parse(payload);
        if (doc.contains("error") && doc.at_or_null("error").is_object()) {
            acc.error_message = doc.at_or_null("error").at_or_null("message").as_string("Gemini 流式接口返回错误");
            return false;
        }
        const auto& cands = doc.at_or_null("candidates").as_array();
        if (!cands.empty()) {
            const auto& parts = cands[0].at_or_null("content").at_or_null("parts").as_array();
            for (const auto& part : parts) {
                std::string text = part.at_or_null("text").as_string();
                if (text.empty()) continue;
                if (part.at_or_null("thought").as_bool(false)) {
                    out_delta.reasoning_delta += text;
                    acc.reasoning_content += text;
                } else {
                    out_delta.text_delta += text;
                    acc.content += text;
                }
            }
        } else if (doc.at_or_null("promptFeedback").contains("blockReason")) {
            std::string br = doc.at_or_null("promptFeedback").at_or_null("blockReason").as_string();
            if (!br.empty()) {
                acc.error_message = "Gemini 内容被拦截：" + br;
                return false;
            }
        }
        if (doc.contains("usageMetadata") && doc.at_or_null("usageMetadata").is_object()) {
            extract_gemini_usage(doc.at_or_null("usageMetadata"), acc.usage);
        }
        return true;
    } catch (...) {
        return false;
    }
}

ModelListResult AiClient::fetch_models_sync(
    const ProviderProfile& profile,
    const std::shared_ptr<CancelToken>& cancel_token) {
    ModelListResult out;
    std::string base = strip_trailing_slash(profile.base_url);
    if (base.empty()) {
        out.error_message = "请先填写 API Base URL。";
        return out;
    }

    std::string cred_err;
    std::string cred = resolve_credential(profile, cred_err);
    if (!cred_err.empty()) {
        out.error_message = cred_err;
        return out;
    }

    std::string prov = lower_copy(profile.provider);
    if (prov == "gemini") {
        std::string url = base + "/models?pageSize=200";
        std::vector<std::pair<std::string, std::string>> hdrs;
        if (profile.auth_mode == "oauth") {
            hdrs.push_back({"Authorization", "Bearer " + cred});
        } else {
            hdrs.push_back({"x-goog-api-key", cred});
        }
        auto http = http_request_sync("GET", url, hdrs, "", 30000, cancel_token);
        if (!http.ok) {
            out.error_message = http.error_message;
            return out;
        }
        return parse_gemini_models_json(http.body);
    }

    if (prov == "claude") {
        std::string url = ends_with(base, "/v1") ? (base + "/models?limit=100") : (base + "/v1/models?limit=100");
        std::vector<std::pair<std::string, std::string>> hdrs = {
            {"anthropic-version", "2023-06-01"},
        };
        if (profile.auth_mode == "api_key") {
            hdrs.push_back({"x-api-key", cred});
        } else {
            hdrs.push_back({"Authorization", "Bearer " + cred});
        }
        auto http = http_request_sync("GET", url, hdrs, "", 30000, cancel_token);
        if (!http.ok) {
            out.error_message = http.error_message;
            return out;
        }
        return parse_anthropic_models_json(http.body);
    }

    std::string url = base + "/models";
    std::vector<std::pair<std::string, std::string>> hdrs;
    if (!cred.empty()) hdrs.push_back({"Authorization", "Bearer " + cred});
    auto http = http_request_sync("GET", url, hdrs, "", 30000, cancel_token);
    if (http.ok) {
        ModelListResult parsed = parse_openai_models_json(prov, http.body);
        if (parsed.ok && !parsed.models.empty()) return parsed;
    }

    if (prov == "ollama") {
        std::string tags_url = extract_origin(base) + "/api/tags";
        auto tags_http = http_request_sync("GET", tags_url, {}, "", 20000, cancel_token);
        if (tags_http.ok) {
            return parse_ollama_tags_json(tags_http.body);
        }
    }

    out.error_message = http.ok ? "接口未返回可用模型列表" : http.error_message;
    return out;
}

ChatCompletionResult AiClient::chat_sync(const ChatCompletionRequest& req) {
    ChatCompletionResult res;
    PreparedProviderRequest prep;
    if (!build_provider_request(req, false, prep, res.error_message)) {
        return res;
    }

    const auto t0 = std::chrono::steady_clock::now();
    auto http = http_request_sync("POST", prep.url, prep.headers, prep.body_json, 180000, req.cancel_token);
    auto t1 = std::chrono::steady_clock::now();
    int64_t ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();

    if (!http.ok) {
        res.cancelled = http.cancelled;
        res.http_status = http.status_code;
        res.error_message = http.error_message;
        return res;
    }

    if (prep.provider == "gemini") {
        res = parse_gemini_generate_response(http.body);
    } else if (prep.provider == "claude") {
        res = parse_anthropic_message_response(http.body);
    } else {
        res = parse_openai_compatible_response(prep.provider, http.body);
    }
    res.http_status = http.status_code;
    res.usage.latency_ms = ms;
    return res;
}

ChatCompletionResult AiClient::chat_stream_sync(
    const ChatCompletionRequest& req,
    StreamCallback on_delta) {
    ChatCompletionResult res;
    PreparedProviderRequest prep;
    if (!build_provider_request(req, true, prep, res.error_message)) {
        return res;
    }

    static constexpr int kBackoffMs[2] = {800, 2000};
    const auto t0 = std::chrono::steady_clock::now();

    for (int attempt = 0; attempt < 3; ++attempt) {
        res = ChatCompletionResult{};
        std::string sse_buf;
        bool any_sse_event = false;
        bool saw_stream_error = false;

        auto process_line = [&](const std::string& line) {
            StreamDelta d;
            bool ok_evt = false;
            if (prep.provider == "gemini") {
                ok_evt = consume_gemini_sse_line(line, res, d);
            } else if (prep.provider == "claude") {
                ok_evt = consume_anthropic_sse_line(line, res, d);
            } else {
                ok_evt = consume_openai_sse_line(prep.provider, line, res, d);
            }
            if (!res.error_message.empty()) {
                saw_stream_error = true;
            }
            if (ok_evt) {
                any_sse_event = true;
            }
            if ((!d.text_delta.empty() || !d.reasoning_delta.empty()) && on_delta) {
                on_delta(d);
            }
        };

        auto on_chunk = [&](const char* data, size_t len) {
            sse_buf.append(data, len);
            size_t nl = std::string::npos;
            while ((nl = sse_buf.find('\n')) != std::string::npos) {
                std::string line = sse_buf.substr(0, nl);
                sse_buf.erase(0, nl + 1);
                process_line(line);
            }
        };

        HttpRawResponse http;
        std::string content_type;
        DWORD win_err = 0;
        bool streamed_any_chunk = execute_winhttp_once(
            "POST", prep.url, prep.headers, prep.body_json, 180000,
            req.cancel_token, on_chunk, http, content_type, win_err);

        if (!sse_buf.empty()) {
            process_line(sse_buf);
            sse_buf.clear();
        }

        auto t1 = std::chrono::steady_clock::now();
        res.usage.latency_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
        res.http_status = http.status_code;
        res.cancelled = http.cancelled || (req.cancel_token && req.cancel_token->is_cancelled());

        if (res.cancelled) {
            res.ok = false;
            res.error_message = "已手动停止生成";
            return res;
        }

        // 部分第三方代理会忽略 stream:true 直接返回普通 application/json，这里无缝兜底
        if (http.ok && !streamed_any_chunk && !http.body.empty()) {
            ChatCompletionResult fallback;
            if (prep.provider == "gemini") {
                fallback = parse_gemini_generate_response(http.body);
            } else if (prep.provider == "claude") {
                fallback = parse_anthropic_message_response(http.body);
            } else {
                fallback = parse_openai_compatible_response(prep.provider, http.body);
            }
            fallback.http_status = http.status_code;
            fallback.usage.latency_ms = res.usage.latency_ms;
            if (fallback.ok && on_delta &&
                (!fallback.content.empty() || !fallback.reasoning_content.empty())) {
                on_delta(StreamDelta{fallback.content, fallback.reasoning_content});
            }
            return fallback;
        }

        if (http.ok && !saw_stream_error) {
            if (any_sse_event || !res.content.empty() || !res.reasoning_content.empty()) {
                res.ok = true;
                return res;
            }
            res.error_message = "流式接口返回为空（未收到有效事件）";
        } else if (saw_stream_error && res.error_message.empty()) {
            res.error_message = "流式生成过程中服务器返回错误";
        } else if (!http.ok && res.error_message.empty()) {
            res.error_message = http.error_message;
        }

        // 仅在尚未收到任何流式切片前，针对 429/5xx/瞬断执行指数退避重试
        bool can_retry = !streamed_any_chunk && !any_sse_event && (attempt < 2) &&
                         (is_retryable_http_status(http.status_code) || is_retryable_winhttp_error(win_err));
        if (!can_retry) {
            res.ok = false;
            return res;
        }

        int wait_ms = std::max(kBackoffMs[attempt], parse_retry_after_ms(http.retry_after));
        interruptible_sleep_ms(wait_ms, req.cancel_token);
        if (req.cancel_token && req.cancel_token->is_cancelled()) {
            res.cancelled = true;
            res.ok = false;
            res.error_message = "已手动停止生成";
            return res;
        }
    }

    res.ok = false;
    return res;
}

ProbeResult AiClient::probe_model_sync(
    const ProviderProfile& profile,
    const std::shared_ptr<CancelToken>& cancel_token) {
    ProbeResult pr;
    ChatCompletionRequest req;
    req.profile = profile;
    req.max_output_tokens = 16;
    req.cancel_token = cancel_token;
    req.messages = {
        {"system", "You are a connectivity test."},
        {"user", "Reply with OK."},
    };
    ChatCompletionResult res = chat_sync(req);
    pr.ok = res.ok;
    pr.latency_ms = res.usage.latency_ms;
    pr.usage = res.usage;
    pr.usage_returned = res.usage.usage_present;
    pr.cache_returned = res.usage.cache_supported;
    pr.thinking_accepted = res.ok;

    if (!res.ok) {
        pr.error_message = res.error_message;
        return pr;
    }

    pr.summary = "实测连通成功（耗时 " + std::to_string(pr.latency_ms) + " ms）| " +
                 std::string(pr.usage_returned ? "支持 Token 统计" : "未返回 Token 统计") +
                 " | " +
                 std::string(pr.cache_returned ? "接口已返回缓存命中字段" : "接口暂未返回缓存字段");
    return pr;
}

} // namespace storygraph::win32
