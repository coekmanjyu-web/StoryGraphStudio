#pragma once

#include "storygraph/models.hpp"
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace storygraph::win32 {

struct ChatMessage {
    std::string role;
    std::string content;
};

struct ProviderProfile {
    std::string provider = "deepseek"; // "deepseek" | "gemini" | "claude" | "qwen" | "openai" | "ollama" | "custom"
    std::string base_url = "https://api.deepseek.com/v1";
    std::string auth_mode = "api_key"; // "api_key" | "oauth" | "account_login"
    std::string api_key;

    // OAuth 2.0 PKCE 凭据
    std::string oauth_client_id;
    std::string oauth_client_secret;
    std::string oauth_auth_url;
    std::string oauth_token_url;
    std::string oauth_scope;
    std::string oauth_access_token;
    std::string oauth_refresh_token;
    int64_t oauth_expires_at = 0;

    // 账号密码登录接口信息（密码不落盘）
    std::string login_url;
    std::string login_username;
    std::string account_label;

    std::string model = "deepseek-flash";
    std::string thinking_level = "auto"; // "off" | "auto" | "low" | "medium" | "high" | "max"
    double temperature = 0.8;
    int max_context_tokens = 12000;

    static ProviderProfile default_for(const std::string& provider);
};

struct ThinkingLevelOption {
    std::string id;
    std::string label;
};

struct ModelCapabilityInfo {
    std::string id;
    std::string display_name;
    std::string provider;
    bool supports_thinking = false;
    std::string thinking_protocol = "none";
    std::vector<ThinkingLevelOption> thinking_levels;
    bool supports_cache = false;
    int context_window = 0;
    bool live_detected = false;
};

struct TokenUsageMetrics {
    bool usage_present = false;
    int64_t input_tokens = 0;
    int64_t output_tokens = 0;
    int64_t thinking_tokens = 0;
    bool cache_supported = false;
    int64_t cache_read_tokens = 0;
    int64_t cache_write_tokens = 0;
    int64_t latency_ms = 0;
};

// 线程安全 WinHTTP 取消令牌（支持立即中断阻塞中的请求/SSE 流，避免句柄双重释放）
struct CancelToken {
    std::atomic<bool> cancelled{false};
    std::mutex handle_mu;
    void* active_handle = nullptr; // HINTERNET

    void cancel();
    bool is_cancelled() const { return cancelled.load(); }
};

struct StreamDelta {
    std::string text_delta;
    std::string reasoning_delta;
};

using StreamCallback = std::function<void(const StreamDelta&)>;

struct ChatCompletionRequest {
    ProviderProfile profile;
    std::vector<ChatMessage> messages;
    std::string cacheable_context;        // 可选稳定背景前缀（自动接入 Claude cache_control 与通用前缀位置）
    int max_output_tokens = 0;            // 0 = 自动
    std::shared_ptr<CancelToken> cancel_token;
};

struct ChatCompletionResult {
    bool ok = false;
    bool cancelled = false;
    int http_status = 0;
    std::string content;
    std::string reasoning_content;
    TokenUsageMetrics usage;
    std::string error_message;
};

struct ModelListResult {
    bool ok = false;
    std::vector<ModelCapabilityInfo> models;
    std::string error_message;
};

struct ProbeResult {
    bool ok = false;
    int64_t latency_ms = 0;
    bool thinking_accepted = false;
    bool usage_returned = false;
    bool cache_returned = false;
    std::string summary;
    std::string error_message;
    TokenUsageMetrics usage;
};

struct HttpRawResponse {
    bool ok = false;
    bool cancelled = false;
    int status_code = 0;
    std::string body;
    std::string retry_after;
    std::string error_message;
};

class AiClient {
public:
    static HttpRawResponse http_request_sync(
        const std::string& method,
        const std::string& full_url,
        const std::vector<std::pair<std::string, std::string>>& headers,
        const std::string& body,
        int receive_timeout_ms = 180000,
        const std::shared_ptr<CancelToken>& cancel_token = nullptr);

    static ChatCompletionResult chat_sync(const ChatCompletionRequest& req);
    static ChatCompletionResult chat_stream_sync(
        const ChatCompletionRequest& req,
        StreamCallback on_delta);

    static ModelListResult fetch_models_sync(
        const ProviderProfile& profile,
        const std::shared_ptr<CancelToken>& cancel_token = nullptr);
    static ProbeResult probe_model_sync(
        const ProviderProfile& profile,
        const std::shared_ptr<CancelToken>& cancel_token = nullptr);

    static ModelCapabilityInfo infer_model_capability(
        const std::string& provider,
        const std::string& model_id,
        int live_thinking_hint = -1, // -1 未知, 0 不支持, 1 支持
        int context_window = 0,
        const std::string& display_name = "");

    // 纯函数解析器（同时供单元测试验证各家协议与 SSE 流式解析）
    static std::string build_request_body_json(const ChatCompletionRequest& req, bool stream = false);
    static ModelListResult parse_gemini_models_json(const std::string& raw);
    static ModelListResult parse_anthropic_models_json(const std::string& raw);
    static ModelListResult parse_openai_models_json(const std::string& provider, const std::string& raw);
    static ModelListResult parse_ollama_tags_json(const std::string& raw);

    static ChatCompletionResult parse_gemini_generate_response(const std::string& raw);
    static ChatCompletionResult parse_anthropic_message_response(const std::string& raw);
    static ChatCompletionResult parse_openai_compatible_response(const std::string& provider, const std::string& raw);

    static bool consume_openai_sse_line(
        const std::string& provider,
        const std::string& line,
        ChatCompletionResult& acc,
        StreamDelta& out_delta);
    static bool consume_anthropic_sse_line(
        const std::string& line,
        ChatCompletionResult& acc,
        StreamDelta& out_delta);
    static bool consume_gemini_sse_line(
        const std::string& line,
        ChatCompletionResult& acc,
        StreamDelta& out_delta);
};

} // namespace storygraph::win32
