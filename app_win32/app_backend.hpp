#pragma once

#include "ai_client.hpp"
#include "oauth_client.hpp"
#include "usage_tracker.hpp"
#include "storygraph/json_lite.hpp"
#include "storygraph/models.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace storygraph::win32 {

struct UiChatEntry {
    std::string role;          // "user" or "assistant"
    std::string text;
    std::string reasoning;
    std::string actions_json;  // normalized JSON array string if present
    bool applied = false;
};

struct SummaryModelConfig {
    bool enabled = false;
    std::string provider = "deepseek";
    std::string model = "deepseek-flash";
};

// AI 生成或划词局部改写的非破坏性候选稿（先对比再决定采纳/追加/放弃）
struct BlockCandidate {
    std::string block_id;
    std::string mode = "generate";       // "generate" | "continue_human" | "rewrite_selection"
    std::string target_field = "content"; // "content" | "human_content"
    std::string old_content;
    std::string candidate_content;
    std::string old_selection;
    std::string new_selection;
    std::string reasoning;
    std::string instruction;
    bool partial_cancelled = false;
};

struct UndoSnapshot {
    enum class Kind { FullProject, SingleBlock, SingleCharacter, SingleLocation, SingleEdge };
    Kind kind = Kind::FullProject;
    storygraph::NovelProject project; // 仅 FullProject 模式使用
    std::string entity_id;
    bool entity_existed = false;
    storygraph::StoryBlock block_data;
    storygraph::Character char_data;
    storygraph::Location loc_data;
    storygraph::GraphEdge edge_data;

    std::string selected_block_id;
    std::string current_parent_id;
    std::string label;
    std::chrono::steady_clock::time_point timestamp;
    std::string coalesce_key;
};

struct SearchHit {
    std::string kind;          // "block" | "character" | "location" | "setting"
    std::string id;
    std::string title;
    std::string field;         // "title" | "prompt" | "summary" | "content" | "timeline_label" | "name" | "role" | "profile" | "description"
    std::string field_label;
    std::string snippet;
    std::string parent_id;
    std::string timeline_label;
};

// 内置可见豆包网页版 WebView2 宿主操作回调（全部在 UI 线程调用）
struct DoubaoHostActions {
    std::function<void(bool)> set_visible;
    std::function<void(int)> set_width;
    std::function<void(const std::string&)> navigate;
    std::function<void()> reload;
    std::function<void(const std::string&, const std::string&)> send_prompt;
    std::function<void(const std::string&)> cancel;
    std::function<void()> capture_latest;
};

class AppBackend {
public:
    AppBackend();
    ~AppBackend();

    void attach_ui(
        HWND owner_hwnd,
        std::function<void(const std::string&)> post_json_cb,
        std::function<void(std::function<void()>)> dispatch_ui_cb,
        DoubaoHostActions doubao_actions = {});
    void detach_ui();

    void handle_web_message(const std::string& raw_json);
    void handle_doubao_web_message(const std::string& raw_json);
    bool handle_close_request(HWND hwnd);

    bool is_dirty() const { return dirty_; }
    std::string window_title_utf8() const;

    // 命令行无头自检：验证引擎、DPAPI 加密、SSE 解析、候选稿与撤销重做、全局搜索、Git 与导出
    static bool run_self_test();

private:
    struct ManagedWorker {
        std::thread thread;
        std::shared_ptr<std::atomic<bool>> done;
    };

    storygraph::NovelProject project_;
    std::string workspace_dir_;
    std::string current_parent_id_;
    std::string selected_block_id_;
    bool dirty_ = false;
    bool ai_busy_ = false;
    std::string ai_task_kind_;
    std::string ai_target_block_id_;
    int id_counter_ = 1000;
    uint64_t project_epoch_ = 1;
    std::vector<UiChatEntry> chat_history_;
    std::map<std::string, BlockCandidate> pending_candidates_;

    // 撤销 / 重做栈（上限 60 步）
    std::vector<UndoSnapshot> undo_stack_;
    std::vector<UndoSnapshot> redo_stack_;

    // 多提供商配置、简述专用轻量模型、实时检测与流量计
    std::string active_provider_ = "deepseek";
    std::map<std::string, ProviderProfile> provider_profiles_;
    SummaryModelConfig summary_config_;
    std::map<std::string, std::vector<ModelCapabilityInfo>> detected_models_;
    bool models_detecting_ = false;
    std::string model_detect_error_;
    bool auth_busy_ = false;
    std::shared_ptr<std::atomic<bool>> oauth_cancel_flag_;
    std::shared_ptr<CancelToken> active_ai_cancel_;
    std::mutex bg_cancels_mu_;
    std::vector<std::shared_ptr<CancelToken>> bg_cancels_;
    bool probe_busy_ = false;
    ProbeResult last_probe_;
    UsageTracker usage_tracker_;

    HWND owner_hwnd_ = nullptr;
    std::function<void(const std::string&)> post_json_;
    std::function<void(std::function<void()>)> dispatch_ui_;
    DoubaoHostActions doubao_actions_;
    bool doubao_visible_ = false;
    int doubao_width_ = 460;
    bool doubao_ready_ = false;
    bool doubao_generating_ = false;
    std::string doubao_url_;
    std::string doubao_title_;
    int doubao_msg_count_ = 0;
    uint64_t doubao_req_seq_ = 0;
    std::string active_doubao_req_id_;
    std::string active_doubao_stream_kind_;
    std::string active_doubao_target_block_id_;
    std::string active_doubao_last_text_;
    std::string active_doubao_last_reasoning_;
    std::function<void(ChatCompletionResult)> active_doubao_on_done_;

    std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);
    std::mutex workers_mu_;
    std::vector<ManagedWorker> workers_;

    // 受管后台线程管理（退出时统一取消并 join，避免 detach 野指针）
    void spawn_worker(std::function<void()> fn);
    void reap_finished_workers();
    void cancel_and_join_workers();
    void register_bg_cancel(const std::shared_ptr<CancelToken>& tok);
    void unregister_bg_cancel(const std::shared_ptr<CancelToken>& tok);

    // 共享字符串/JSON辅助
    static std::string trim_str(const std::string& s);
    static std::string strip_markdown_fence(const std::string& raw);
    static const std::vector<std::string>& all_provider_ids();
    static storygraph::JsonValue cap_to_json(const ModelCapabilityInfo& c);

    // 本地配置与模型配置文件管理 (app_backend_config.cpp)
    std::filesystem::path app_config_dir() const;
    std::filesystem::path app_config_path() const;
    void init_default_profiles();
    ProviderProfile& active_profile();
    const ProviderProfile& active_profile() const;
    ProviderProfile resolve_summary_profile() const;
    void sync_project_ai_config();
    bool has_usable_credential(const ProviderProfile& prof) const;
    void load_app_config();
    void save_app_config() const;
    void handle_config_message(const std::string& type, const storygraph::JsonValue& msg);
    void start_detect_models(bool silent_on_error = false);
    void start_probe_model();
    void start_oauth_login();
    void start_account_login(const std::string& login_url, const std::string& username, const std::string& password);

    // 工程加载/保存与状态同步 (app_backend.cpp)
    void load_demo_project_internal();
    void advance_id_counter_from_project();
    std::string next_id(const std::string& prefix);
    void set_dirty(bool dirty);
    void update_host_window_title() const;
    void push_full_state() const;
    void push_dirty_flag() const;
    void push_toast(const std::string& msg, bool is_error = false) const;
    void post_json_obj(const storygraph::JsonValue& val) const;

    bool open_workspace_dir(const std::string& dir_utf8, bool save_to_config = true);
    bool save_workspace_dir(const std::string& dir_utf8, bool save_to_config = true);
    bool save_workspace_interactive(HWND hwnd);
    bool confirm_discard_or_save_if_dirty(HWND hwnd, const wchar_t* prompt_text);

    static std::string pick_folder_dialog(HWND owner, const std::wstring& title);
    static std::string pick_save_file_dialog(
        HWND owner,
        const std::wstring& title,
        const std::wstring& default_filename,
        const std::wstring& filter_label,
        const std::wstring& filter_pattern,
        const std::wstring& default_ext);

    // 撤销/重做、图谱 CRUD、全局搜索与 Git/导出 (app_backend_graph.cpp)
    void clear_undo_history();
    void push_undo_snapshot(const std::string& label, const std::string& coalesce_key = "");
    void push_block_undo_snapshot(const std::string& block_id, const storygraph::StoryBlock& prev_block, const std::string& label, const std::string& coalesce_key = "");
    void push_char_undo_snapshot(const std::string& char_id, const storygraph::Character& prev_char, const std::string& label, const std::string& coalesce_key = "");
    void push_loc_undo_snapshot(const std::string& loc_id, const storygraph::Location& prev_loc, const std::string& label, const std::string& coalesce_key = "");
    void push_edge_undo_snapshot(const std::string& edge_id, const storygraph::GraphEdge& prev_edge, const std::string& label, const std::string& coalesce_key = "");
    void push_selection_changed();
    void push_block_patch(const std::string& block_id);
    bool perform_undo();
    bool perform_redo();
    void reconcile_ui_selection();
    std::vector<SearchHit> search_project(const std::string& query, const std::string& scope = "all") const;
    bool handle_graph_or_tool_message(const std::string& type, const storygraph::JsonValue& msg);

    std::string create_block_from_json(const storygraph::JsonValue& payload);
    bool update_block_from_json(const storygraph::JsonValue& payload, bool* changed_out = nullptr);
    bool delete_block_recursive(const std::string& block_id);
    bool handle_hybrid_transfer(const std::string& block_id, const std::string& action);
    std::string create_edge_from_json(const storygraph::JsonValue& payload);
    bool update_edge_from_json(const storygraph::JsonValue& payload);
    bool delete_edge_by_id(const std::string& edge_id);
    std::string create_character_from_json(const storygraph::JsonValue& payload);
    bool update_character_from_json(const storygraph::JsonValue& payload);
    bool delete_character_by_id(const std::string& char_id);
    std::string create_location_from_json(const storygraph::JsonValue& payload);
    bool update_location_from_json(const storygraph::JsonValue& payload);
    bool delete_location_by_id(const std::string& loc_id);
    std::string create_setting_from_json(const storygraph::JsonValue& payload);
    bool update_setting_from_json(const storygraph::JsonValue& payload, bool* changed_out = nullptr);
    bool delete_setting_by_id(const std::string& setting_id);

    // 流式 AI 生成、候选稿对比、划词局部改写、简述轻量模型与讨论调线 (app_backend_ai.cpp)
    void execute_stream_with_refresh(
        ChatCompletionRequest req,
        std::string task_type,
        std::string stream_kind,
        std::string target_block_id,
        std::function<void(ChatCompletionResult)> on_ui_done);
    void start_generate_block(const std::string& block_id, bool continue_from_human = false);
    void start_rewrite_selection(
        const std::string& block_id,
        const std::string& before_text,
        const std::string& selected_text,
        const std::string& after_text,
        const std::string& mode,
        const std::string& instruction,
        const std::string& target_field = "content");
    void start_generate_summary(const std::string& block_id, bool triggered_after_write);
    void start_review_block(const std::string& block_id);
    void start_chat(const std::string& user_message, bool auto_apply);
    void cancel_ai_task();
    bool accept_candidate(
        const std::string& block_id,
        const std::string& apply_mode,
        bool auto_summary,
        const std::string& target_field_override = "");
    bool discard_candidate(const std::string& block_id);
    bool apply_actions_json(const std::string& actions_json, std::string* report_out = nullptr);
    static std::string extract_actions_json_from_reply(const std::string& reply);

    // 内置豆包状态推送与序列化
    storygraph::JsonValue build_doubao_state_json() const;
    void push_doubao_status() const;

    // 序列化
    ModelCapabilityInfo resolve_active_capability() const;
    storygraph::JsonValue build_full_state_json() const;
    storygraph::JsonValue build_git_info_json() const;
};

} // namespace storygraph::win32
