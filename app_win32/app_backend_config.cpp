#include "storygraph/project_store.hpp"
#include "app_backend.hpp"
#include "secret_store.hpp"

#include "storygraph/json_lite.hpp"
#include "storygraph/utf8_path.hpp"

#include <shlobj.h>

#include <ctime>
#include <fstream>
#include <sstream>

namespace storygraph::win32 {

std::filesystem::path AppBackend::app_config_dir() const {
    PWSTR local_app_data = nullptr;
    std::filesystem::path base;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local_app_data)) && local_app_data) {
        base = std::filesystem::path(local_app_data);
        CoTaskMemFree(local_app_data);
    } else {
        base = std::filesystem::temp_directory_path();
    }
    return base / "StoryGraphStudio";
}

std::filesystem::path AppBackend::app_config_path() const {
    return app_config_dir() / "config.json";
}

void AppBackend::init_default_profiles() {
    provider_profiles_.clear();
    for (const auto& pid : all_provider_ids()) {
        provider_profiles_[pid] = ProviderProfile::default_for(pid);
    }
    active_provider_ = "deepseek";
    summary_config_ = SummaryModelConfig{};
}

ProviderProfile& AppBackend::active_profile() {
    auto it = provider_profiles_.find(active_provider_);
    if (it == provider_profiles_.end()) {
        active_provider_ = "deepseek";
        return provider_profiles_["deepseek"];
    }
    return it->second;
}

const ProviderProfile& AppBackend::active_profile() const {
    auto it = provider_profiles_.find(active_provider_);
    if (it == provider_profiles_.end()) {
        return provider_profiles_.at("deepseek");
    }
    return it->second;
}

ProviderProfile AppBackend::resolve_summary_profile() const {
    ProviderProfile p = active_profile();
    if (summary_config_.enabled && provider_profiles_.count(summary_config_.provider)) {
        p = provider_profiles_.at(summary_config_.provider);
        std::string sm = trim_str(summary_config_.model);
        if (!sm.empty()) p.model = sm;
    }
    // 简述任务始终关闭高耗时/高成本的思考模式，保持低温度精准提取要点
    p.thinking_level = "off";
    p.temperature = 0.3;
    return p;
}

void AppBackend::sync_project_ai_config() {
    const auto& p = active_profile();
    project_.ai_config.provider = p.provider;
    project_.ai_config.auth_mode = p.auth_mode;
    project_.ai_config.base_url = p.base_url;
    project_.ai_config.api_key = p.api_key;
    project_.ai_config.model = p.model;
    project_.ai_config.thinking_level = p.thinking_level;
    project_.ai_config.temperature = p.temperature;
    project_.ai_config.max_context_tokens = p.max_context_tokens;
}

bool AppBackend::has_usable_credential(const ProviderProfile& prof) const {
    if (prof.provider == "doubao_web") return true;
    if (prof.provider == "ollama") return !trim_str(prof.base_url).empty();
    if (prof.auth_mode == "oauth") return !trim_str(prof.oauth_access_token).empty();
    return !trim_str(prof.api_key).empty();
}

void AppBackend::load_app_config() {
    std::filesystem::path cfg_path = app_config_path();
    std::error_code ec;
    if (!std::filesystem::exists(cfg_path, ec)) return;

    std::ifstream ifs(cfg_path, std::ios::binary);
    if (!ifs) return;
    std::ostringstream oss;
    oss << ifs.rdbuf();

    bool migrated_plaintext = false;
    auto dec_secret = [&](const std::string& raw) -> std::string {
        if (raw.empty()) return "";
        bool was_plain = false;
        std::string out = SecretStore::unprotect_utf8(raw, &was_plain);
        if (was_plain) migrated_plaintext = true;
        return out;
    };

    try {
        JsonValue j = JsonValue::parse(oss.str());
        workspace_dir_ = j.at_or_null("last_workspace").as_string();
        std::string ap = j.at_or_null("active_provider").as_string();
        if (!ap.empty() && provider_profiles_.count(ap)) {
            active_provider_ = ap;
        }
        if (j.contains("upstream_tail_chars")) {
            project_.ai_config.upstream_tail_chars = std::max(0, j.at_or_null("upstream_tail_chars").as_int(600));
        }
        if (j.contains("max_chat_context_tokens")) {
            project_.ai_config.max_chat_context_tokens = std::max(512, j.at_or_null("max_chat_context_tokens").as_int(8000));
        }

        const auto& sc = j.at_or_null("summary_model");
        if (sc.is_object()) {
            summary_config_.enabled = sc.at_or_null("enabled").as_bool(false);
            std::string sp = sc.at_or_null("provider").as_string(summary_config_.provider);
            if (provider_profiles_.count(sp)) summary_config_.provider = sp;
            summary_config_.model = trim_str(sc.at_or_null("model").as_string(summary_config_.model));
        }

        const auto& profs = j.at_or_null("provider_profiles");
        if (profs.is_object()) {
            for (const auto& [pid, pj] : profs.as_object()) {
                if (!provider_profiles_.count(pid)) continue;
                auto& dst = provider_profiles_[pid];
                dst.base_url = pj.at_or_null("base_url").as_string(dst.base_url);
                dst.auth_mode = pj.at_or_null("auth_mode").as_string(dst.auth_mode);
                dst.api_key = dec_secret(pj.at_or_null("api_key").as_string());
                dst.oauth_client_id = pj.at_or_null("oauth_client_id").as_string();
                dst.oauth_client_secret = dec_secret(pj.at_or_null("oauth_client_secret").as_string());
                dst.oauth_auth_url = pj.at_or_null("oauth_auth_url").as_string(dst.oauth_auth_url);
                dst.oauth_token_url = pj.at_or_null("oauth_token_url").as_string(dst.oauth_token_url);
                dst.oauth_scope = pj.at_or_null("oauth_scope").as_string(dst.oauth_scope);
                dst.oauth_access_token = dec_secret(pj.at_or_null("oauth_access_token").as_string());
                dst.oauth_refresh_token = dec_secret(pj.at_or_null("oauth_refresh_token").as_string());
                dst.oauth_expires_at = pj.at_or_null("oauth_expires_at").as_i64(0);
                dst.login_url = pj.at_or_null("login_url").as_string();
                dst.login_username = pj.at_or_null("login_username").as_string();
                dst.account_label = pj.at_or_null("account_label").as_string();
                dst.model = pj.at_or_null("model").as_string(dst.model);
                dst.thinking_level = pj.at_or_null("thinking_level").as_string(dst.thinking_level);
                dst.temperature = pj.at_or_null("temperature").as_double(dst.temperature);
                dst.max_context_tokens = pj.at_or_null("max_context_tokens").as_int(dst.max_context_tokens);
            }
        } else {
            // 兼容旧版单配置自动迁移
            auto& dst = provider_profiles_["deepseek"];
            std::string url = j.at_or_null("base_url").as_string();
            std::string key = dec_secret(j.at_or_null("api_key").as_string());
            std::string model = j.at_or_null("model").as_string();
            if (!url.empty()) dst.base_url = url;
            if (!key.empty()) dst.api_key = key;
            if (!model.empty()) dst.model = model;
            if (j.contains("temperature")) dst.temperature = j.at_or_null("temperature").as_double(dst.temperature);
            if (j.contains("max_context_tokens")) dst.max_context_tokens = j.at_or_null("max_context_tokens").as_int(dst.max_context_tokens);
        }
        sync_project_ai_config();
        if (migrated_plaintext) {
            save_app_config();
        }
    } catch (...) {
    }
}

void AppBackend::save_app_config() const {
    std::filesystem::path cfg_path = app_config_path();
    std::error_code ec;
    std::filesystem::create_directories(cfg_path.parent_path(), ec);

    const auto& ap = active_profile();
    JsonValue j = JsonValue::object();
    j["last_workspace"] = workspace_dir_;
    j["active_provider"] = active_provider_;
    j["base_url"] = ap.base_url;
    j["model"] = ap.model;
    j["temperature"] = ap.temperature;
    j["max_context_tokens"] = ap.max_context_tokens;
    j["upstream_tail_chars"] = project_.ai_config.upstream_tail_chars;
    j["max_chat_context_tokens"] = project_.ai_config.max_chat_context_tokens;
    j["dpapi_encrypted"] = true;

    JsonValue sc = JsonValue::object();
    sc["enabled"] = summary_config_.enabled;
    sc["provider"] = summary_config_.provider;
    sc["model"] = summary_config_.model;
    j["summary_model"] = std::move(sc);

    JsonValue profs = JsonValue::object();
    for (const auto& [pid, p] : provider_profiles_) {
        JsonValue pj = JsonValue::object();
        pj["base_url"] = p.base_url;
        pj["auth_mode"] = p.auth_mode;
        pj["api_key"] = SecretStore::protect_utf8(p.api_key);
        pj["oauth_client_id"] = p.oauth_client_id;
        pj["oauth_client_secret"] = SecretStore::protect_utf8(p.oauth_client_secret);
        pj["oauth_auth_url"] = p.oauth_auth_url;
        pj["oauth_token_url"] = p.oauth_token_url;
        pj["oauth_scope"] = p.oauth_scope;
        pj["oauth_access_token"] = SecretStore::protect_utf8(p.oauth_access_token);
        pj["oauth_refresh_token"] = SecretStore::protect_utf8(p.oauth_refresh_token);
        pj["oauth_expires_at"] = p.oauth_expires_at;
        pj["login_url"] = p.login_url;
        pj["login_username"] = p.login_username;
        pj["account_label"] = p.account_label;
        pj["model"] = p.model;
        pj["thinking_level"] = p.thinking_level;
        pj["temperature"] = p.temperature;
        pj["max_context_tokens"] = p.max_context_tokens;
        profs[pid] = std::move(pj);
    }
    j["provider_profiles"] = std::move(profs);

    ProjectStore::atomic_write_text_file(cfg_path, j.dump(2) + "\n");
}

void AppBackend::start_detect_models(bool silent_on_error) {
    if (models_detecting_) return;
    ProviderProfile prof = active_profile();
    if (prof.provider == "doubao_web") {
        detected_models_["doubao_web"] = {AiClient::infer_model_capability("doubao_web", "doubao-web")};
        model_detect_error_.clear();
        push_full_state();
        if (!silent_on_error) {
            push_toast("豆包网页版通过右侧内置浏览器直连，可直接在豆包页面内切换对话与深度思考", false);
        }
        return;
    }
    models_detecting_ = true;
    model_detect_error_.clear();
    push_full_state();

    auto alive = alive_;
    auto cancel_tok = std::make_shared<CancelToken>();
    register_bg_cancel(cancel_tok);

    spawn_worker([this, alive, cancel_tok, prof = std::move(prof), silent_on_error]() mutable {
        bool refreshed = false;
        OAuthLoginResult ref_res;
        if (prof.auth_mode == "oauth" &&
            !prof.oauth_refresh_token.empty() &&
            prof.oauth_expires_at > 0 &&
            static_cast<int64_t>(std::time(nullptr)) + 120 >= prof.oauth_expires_at) {
            ref_res = OAuthClient::refresh_oauth_token_sync(prof);
            if (ref_res.ok) {
                prof.oauth_access_token = ref_res.access_token;
                prof.oauth_refresh_token = ref_res.refresh_token;
                prof.oauth_expires_at = ref_res.expires_at;
                refreshed = true;
            }
        }

        ModelListResult res = AiClient::fetch_models_sync(prof, cancel_tok);
        unregister_bg_cancel(cancel_tok);
        if (!alive->load() || !dispatch_ui_) return;
        dispatch_ui_([this, alive, refreshed, ref_res, prov = prof.provider, silent_on_error, res = std::move(res)]() mutable {
            if (!alive->load()) return;
            models_detecting_ = false;
            if (refreshed && provider_profiles_.count(prov)) {
                auto& dst = provider_profiles_[prov];
                dst.oauth_access_token = ref_res.access_token;
                dst.oauth_refresh_token = ref_res.refresh_token;
                dst.oauth_expires_at = ref_res.expires_at;
                save_app_config();
            }

            if (!res.ok) {
                model_detect_error_ = res.error_message;
                push_full_state();
                if (!silent_on_error) push_toast("实时模型检测失败：" + res.error_message, true);
                return;
            }

            model_detect_error_.clear();
            detected_models_[prov] = res.models;
            if (prov == active_provider_ && !res.models.empty()) {
                auto& ap = active_profile();
                bool cur_found = false;
                for (const auto& m : res.models) {
                    if (m.id == ap.model) {
                        cur_found = true;
                        break;
                    }
                }
                if (ap.model.empty() || !cur_found) {
                    ap.model = res.models.front().id;
                    sync_project_ai_config();
                    save_app_config();
                }
            }
            push_full_state();
            if (!silent_on_error) {
                push_toast("已实时检测到 " + std::to_string(res.models.size()) + " 个可用模型", false);
            }
        });
    });
}

void AppBackend::start_probe_model() {
    if (probe_busy_) return;
    ProviderProfile prof = active_profile();
    if (prof.provider == "doubao_web") {
        doubao_visible_ = true;
        if (doubao_actions_.set_visible) doubao_actions_.set_visible(true);
        ProbeResult pr;
        pr.ok = doubao_ready_;
        pr.latency_ms = 0;
        if (doubao_ready_) {
            pr.summary = "豆包网页输入框已就绪（当前页：" + (doubao_title_.empty() ? "豆包" : doubao_title_) + "）";
        } else {
            pr.error_message = "右侧豆包网页尚未检测到输入框，请先完成登录并打开对话页";
        }
        last_probe_ = pr;
        push_full_state();
        push_toast(pr.ok ? pr.summary : pr.error_message, !pr.ok);
        return;
    }
    probe_busy_ = true;
    push_full_state();

    auto alive = alive_;
    auto cancel_tok = std::make_shared<CancelToken>();
    register_bg_cancel(cancel_tok);

    spawn_worker([this, alive, cancel_tok, prof = std::move(prof)]() mutable {
        bool refreshed = false;
        OAuthLoginResult ref_res;
        if (prof.auth_mode == "oauth" &&
            !prof.oauth_refresh_token.empty() &&
            prof.oauth_expires_at > 0 &&
            static_cast<int64_t>(std::time(nullptr)) + 120 >= prof.oauth_expires_at) {
            ref_res = OAuthClient::refresh_oauth_token_sync(prof);
            if (ref_res.ok) {
                prof.oauth_access_token = ref_res.access_token;
                prof.oauth_refresh_token = ref_res.refresh_token;
                prof.oauth_expires_at = ref_res.expires_at;
                refreshed = true;
            }
        }

        ProbeResult pr = AiClient::probe_model_sync(prof, cancel_tok);
        unregister_bg_cancel(cancel_tok);
        if (!alive->load() || !dispatch_ui_) return;
        dispatch_ui_([this, alive, refreshed, ref_res, prof, pr = std::move(pr)]() mutable {
            if (!alive->load()) return;
            probe_busy_ = false;
            if (refreshed && provider_profiles_.count(prof.provider)) {
                auto& dst = provider_profiles_[prof.provider];
                dst.oauth_access_token = ref_res.access_token;
                dst.oauth_refresh_token = ref_res.refresh_token;
                dst.oauth_expires_at = ref_res.expires_at;
                save_app_config();
            }
            last_probe_ = pr;
            if (pr.ok && pr.usage.usage_present) {
                usage_tracker_.record(prof.provider, prof.model, "实时探测", pr.usage);
            }
            push_full_state();
            push_toast(pr.ok ? pr.summary : ("模型探测失败：" + pr.error_message), !pr.ok);
        });
    });
}

void AppBackend::start_oauth_login() {
    if (auth_busy_) return;
    if (oauth_cancel_flag_) oauth_cancel_flag_->store(true);
    oauth_cancel_flag_ = std::make_shared<std::atomic<bool>>(false);
    auth_busy_ = true;
    push_full_state();

    ProviderProfile prof = active_profile();
    auto alive = alive_;
    auto cancel_flag = oauth_cancel_flag_;

    spawn_worker([this, alive, cancel_flag, prof = std::move(prof)]() {
        OAuthLoginResult res = OAuthClient::start_oauth_pkce_sync(prof, cancel_flag);
        if (!alive->load() || !dispatch_ui_) return;
        dispatch_ui_([this, alive, prov = prof.provider, res = std::move(res)]() {
            if (!alive->load()) return;
            auth_busy_ = false;
            if (!res.ok) {
                push_full_state();
                push_toast(res.error_message, true);
                return;
            }
            auto& dst = provider_profiles_[prov];
            dst.auth_mode = "oauth";
            dst.oauth_access_token = res.access_token;
            dst.oauth_refresh_token = res.refresh_token;
            dst.oauth_expires_at = res.expires_at;
            dst.account_label = res.account_label;
            sync_project_ai_config();
            save_app_config();
            push_full_state();
            push_toast("OAuth 浏览器登录成功！正在检测可用模型...", false);
            if (prov == active_provider_) {
                start_detect_models(true);
            }
        });
    });
}

void AppBackend::start_account_login(
    const std::string& login_url,
    const std::string& username,
    const std::string& password) {
    if (auth_busy_) return;
    auth_busy_ = true;
    push_full_state();

    std::string prov = active_provider_;
    auto alive = alive_;

    spawn_worker([this, alive, prov, login_url, username, password]() {
        AccountLoginResult res = OAuthClient::account_password_login_sync(login_url, username, password);
        if (!alive->load() || !dispatch_ui_) return;
        dispatch_ui_([this, alive, prov, login_url, username, res = std::move(res)]() {
            if (!alive->load()) return;
            auth_busy_ = false;
            if (!res.ok) {
                push_full_state();
                push_toast(res.error_message, true);
                return;
            }
            auto& dst = provider_profiles_[prov];
            dst.auth_mode = "account_login";
            dst.login_url = login_url;
            dst.login_username = username;
            dst.api_key = res.token;
            dst.account_label = res.account_label;
            sync_project_ai_config();
            save_app_config();
            push_full_state();
            push_toast("账号登录成功：" + res.account_label, false);
            if (prov == active_provider_) {
                start_detect_models(true);
            }
        });
    });
}

void AppBackend::handle_config_message(const std::string& type, const JsonValue& msg) {
    if (type == "switch_provider") {
        std::string pid = msg.at_or_null("provider").as_string();
        if (provider_profiles_.count(pid)) {
            active_provider_ = pid;
            last_probe_ = ProbeResult{};
            model_detect_error_.clear();
            if (pid == "doubao_web" && !doubao_visible_) {
                doubao_visible_ = true;
                if (doubao_actions_.set_visible) doubao_actions_.set_visible(true);
            }
            sync_project_ai_config();
            save_app_config();
            push_full_state();
            if (has_usable_credential(active_profile()) && !detected_models_.count(pid)) {
                start_detect_models(true);
            }
        }
        return;
    }
    if (type == "select_model") {
        std::string m = trim_str(msg.at_or_null("model").as_string());
        if (!m.empty()) {
            auto& ap = active_profile();
            ap.model = m;
            auto cap = resolve_active_capability();
            if (!cap.supports_thinking) {
                ap.thinking_level = "auto";
            } else if (!cap.thinking_levels.empty()) {
                bool ok_lvl = false;
                for (const auto& opt : cap.thinking_levels) {
                    if (opt.id == ap.thinking_level) { ok_lvl = true; break; }
                }
                if (!ok_lvl) ap.thinking_level = cap.thinking_levels.front().id;
            }
            last_probe_ = ProbeResult{};
            sync_project_ai_config();
            save_app_config();
            push_full_state();
        }
        return;
    }
    if (type == "select_thinking_level") {
        active_profile().thinking_level = msg.at_or_null("thinkingLevel").as_string("auto");
        sync_project_ai_config();
        save_app_config();
        push_full_state();
        return;
    }
    if (type == "save_summary_config") {
        summary_config_.enabled = msg.at_or_null("enabled").as_bool(summary_config_.enabled);
        std::string sp = msg.at_or_null("provider").as_string(summary_config_.provider);
        if (provider_profiles_.count(sp)) summary_config_.provider = sp;
        summary_config_.model = trim_str(msg.at_or_null("model").as_string(summary_config_.model));
        save_app_config();
        push_full_state();
        push_toast("简述专用轻量模型设置已保存", false);
        return;
    }
    if (type == "save_provider_config" || type == "save_ai_config") {
        std::string pid = msg.at_or_null("provider").as_string(active_provider_);
        if (provider_profiles_.count(pid)) {
            active_provider_ = pid;
        }
        auto& p = active_profile();
        if (msg.contains("baseUrl")) p.base_url = trim_str(msg.at_or_null("baseUrl").as_string(p.base_url));
        if (msg.contains("authMode")) p.auth_mode = msg.at_or_null("authMode").as_string(p.auth_mode);
        if (msg.contains("apiKey")) p.api_key = msg.at_or_null("apiKey").as_string();
        if (msg.contains("oauthClientId")) p.oauth_client_id = trim_str(msg.at_or_null("oauthClientId").as_string());
        if (msg.contains("oauthClientSecret")) p.oauth_client_secret = trim_str(msg.at_or_null("oauthClientSecret").as_string());
        if (msg.contains("oauthAuthUrl")) p.oauth_auth_url = trim_str(msg.at_or_null("oauthAuthUrl").as_string());
        if (msg.contains("oauthTokenUrl")) p.oauth_token_url = trim_str(msg.at_or_null("oauthTokenUrl").as_string());
        if (msg.contains("oauthScope")) p.oauth_scope = trim_str(msg.at_or_null("oauthScope").as_string());
        if (msg.contains("loginUrl")) p.login_url = trim_str(msg.at_or_null("loginUrl").as_string());
        if (msg.contains("loginUsername")) p.login_username = trim_str(msg.at_or_null("loginUsername").as_string());
        if (msg.contains("model")) p.model = trim_str(msg.at_or_null("model").as_string(p.model));
        if (msg.contains("thinkingLevel")) p.thinking_level = msg.at_or_null("thinkingLevel").as_string(p.thinking_level);
        if (msg.contains("temperature")) p.temperature = msg.at_or_null("temperature").as_double(p.temperature);
        if (msg.contains("maxContextTokens")) {
            p.max_context_tokens = std::max(0, msg.at_or_null("maxContextTokens").as_int(p.max_context_tokens));
        }
        if (msg.contains("upstreamTailChars")) {
            int tail = std::max(0, msg.at_or_null("upstreamTailChars").as_int(project_.ai_config.upstream_tail_chars));
            if (tail != project_.ai_config.upstream_tail_chars) {
                project_.ai_config.upstream_tail_chars = tail;
                set_dirty(true);
            }
        }
        if (msg.contains("maxChatContextTokens")) {
            int chat_lim = std::max(512, msg.at_or_null("maxChatContextTokens").as_int(project_.ai_config.max_chat_context_tokens));
            if (chat_lim != project_.ai_config.max_chat_context_tokens) {
                project_.ai_config.max_chat_context_tokens = chat_lim;
                set_dirty(true);
            }
        }
        if (msg.contains("summaryModel") && msg.at_or_null("summaryModel").is_object()) {
            const auto& sm = msg.at_or_null("summaryModel");
            summary_config_.enabled = sm.at_or_null("enabled").as_bool(summary_config_.enabled);
            std::string sp = sm.at_or_null("provider").as_string(summary_config_.provider);
            if (provider_profiles_.count(sp)) summary_config_.provider = sp;
            summary_config_.model = trim_str(sm.at_or_null("model").as_string(summary_config_.model));
        }
        if (msg.contains("globalStylePrompt")) {
            std::string gs = msg.at_or_null("globalStylePrompt").as_string();
            if (gs != project_.global_style_prompt) {
                push_undo_snapshot("修改全局文风设置");
                project_.global_style_prompt = std::move(gs);
                set_dirty(true);
            }
        }
        sync_project_ai_config();
        save_app_config();
        push_full_state();
        push_toast("AI 配置已通过 DPAPI 加密保存至本机（绝不写入小说仓库）", false);
        if (msg.at_or_null("detectModels").as_bool(true) && has_usable_credential(p)) {
            start_detect_models(true);
        }
        return;
    }
    if (type == "detect_models") {
        if (msg.contains("baseUrl")) active_profile().base_url = trim_str(msg.at_or_null("baseUrl").as_string());
        if (msg.contains("apiKey")) active_profile().api_key = msg.at_or_null("apiKey").as_string();
        if (msg.contains("authMode")) active_profile().auth_mode = msg.at_or_null("authMode").as_string();
        sync_project_ai_config();
        save_app_config();
        start_detect_models(false);
        return;
    }
    if (type == "probe_model") {
        if (msg.contains("model")) active_profile().model = trim_str(msg.at_or_null("model").as_string());
        if (msg.contains("thinkingLevel")) active_profile().thinking_level = msg.at_or_null("thinkingLevel").as_string("auto");
        sync_project_ai_config();
        save_app_config();
        start_probe_model();
        return;
    }
    if (type == "oauth_login") {
        auto& p = active_profile();
        if (msg.contains("oauthClientId")) p.oauth_client_id = trim_str(msg.at_or_null("oauthClientId").as_string());
        if (msg.contains("oauthClientSecret")) p.oauth_client_secret = trim_str(msg.at_or_null("oauthClientSecret").as_string());
        if (msg.contains("oauthAuthUrl")) p.oauth_auth_url = trim_str(msg.at_or_null("oauthAuthUrl").as_string());
        if (msg.contains("oauthTokenUrl")) p.oauth_token_url = trim_str(msg.at_or_null("oauthTokenUrl").as_string());
        if (msg.contains("oauthScope")) p.oauth_scope = trim_str(msg.at_or_null("oauthScope").as_string());
        save_app_config();
        start_oauth_login();
        return;
    }
    if (type == "oauth_cancel") {
        if (oauth_cancel_flag_) oauth_cancel_flag_->store(true);
        auth_busy_ = false;
        push_full_state();
        return;
    }
    if (type == "account_login") {
        start_account_login(
            msg.at_or_null("loginUrl").as_string(),
            msg.at_or_null("username").as_string(),
            msg.at_or_null("password").as_string());
        return;
    }
    if (type == "logout_provider") {
        auto& p = active_profile();
        p.oauth_access_token.clear();
        p.oauth_refresh_token.clear();
        p.oauth_expires_at = 0;
        p.account_label.clear();
        if (p.auth_mode == "account_login") p.api_key.clear();
        sync_project_ai_config();
        save_app_config();
        push_full_state();
        push_toast("已退出当前认证登录状态", false);
        return;
    }
    if (type == "usage_clear_model") {
        std::string key = msg.at_or_null("key").as_string();
        if (usage_tracker_.clear_model(key)) {
            push_full_state();
            push_toast("已清空该模型流量统计", false);
        }
        return;
    }
    if (type == "usage_clear_all") {
        usage_tracker_.clear_all();
        push_full_state();
        push_toast("已清空全部模型流量统计", false);
        return;
    }
    if (type == "usage_export_csv") {
        std::string out_path = pick_save_file_dialog(
            owner_hwnd_,
            L"导出 Token 流量账单 (.csv)",
            L"StoryGraph_Token_Usage.csv",
            L"CSV 表格文件 (*.csv)",
            L"*.csv",
            L"csv");
        if (out_path.empty()) return;
        std::string err;
        bool ok = usage_tracker_.export_csv(path_from_utf8(out_path), &err);
        push_toast(ok ? ("Token 账单已导出至：" + out_path) : err, !ok);
        return;
    }
}

} // namespace storygraph::win32
