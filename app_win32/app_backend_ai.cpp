#include "app_backend.hpp"
#include "doubao_bridge_script.hpp"

#include "storygraph/context_compiler.hpp"

#include <chrono>
#include <ctime>
#include <mutex>

namespace storygraph::win32 {

void AppBackend::cancel_ai_task() {
    if (!active_doubao_req_id_.empty()) {
        std::string rid = active_doubao_req_id_;
        if (doubao_actions_.cancel) doubao_actions_.cancel(rid);
        push_toast("正在停止右侧豆包网页生成...", false);
        return;
    }
    if (active_ai_cancel_) {
        active_ai_cancel_->cancel();
        push_toast("正在停止当前 AI 生成...", false);
    }
}

void AppBackend::execute_stream_with_refresh(
    ChatCompletionRequest req,
    std::string task_type,
    std::string stream_kind,
    std::string target_block_id,
    std::function<void(ChatCompletionResult)> on_ui_done) {
    auto cancel_tok = std::make_shared<CancelToken>();
    active_ai_cancel_ = cancel_tok;
    ai_task_kind_ = stream_kind;
    ai_target_block_id_ = target_block_id;
    req.cancel_token = cancel_tok;

    {
        JsonValue reset_ev = JsonValue::object();
        reset_ev["type"] = "ai_stream_delta";
        reset_ev["taskKind"] = stream_kind;
        reset_ev["blockId"] = target_block_id;
        reset_ev["model"] = req.profile.model;
        reset_ev["textDelta"] = "";
        reset_ev["reasoningDelta"] = "";
        reset_ev["reset"] = true;
        post_json_obj(reset_ev);
    }

    // 豆包网页版（内置可见 WebView2 浏览器桥接）：自动填入 Prompt、点击发送并抓取返回内容
    if (req.profile.provider == "doubao_web") {
        if (!doubao_actions_.send_prompt) {
            ChatCompletionResult err;
            err.ok = false;
            err.error_message = "内置豆包浏览器宿主未就绪，请先点击顶部「🌐 豆包网页」打开面板。";
            if (on_ui_done) on_ui_done(std::move(err));
            return;
        }
        if (!doubao_visible_) {
            doubao_visible_ = true;
            if (doubao_actions_.set_visible) doubao_actions_.set_visible(true);
        }
        std::string req_id = "db_" + std::to_string(++doubao_req_seq_);
        active_doubao_req_id_ = req_id;
        active_doubao_stream_kind_ = stream_kind;
        active_doubao_target_block_id_ = target_block_id;
        active_doubao_last_text_.clear();
        active_doubao_last_reasoning_.clear();
        active_doubao_on_done_ = std::move(on_ui_done);
        push_doubao_status();

        std::string web_prompt = build_doubao_web_prompt(req);
        doubao_actions_.send_prompt(req_id, web_prompt);
        return;
    }

    auto alive = alive_;
    spawn_worker([this, alive, cancel_tok, req = std::move(req), task_type = std::move(task_type),
                  stream_kind = std::move(stream_kind), target_block_id = std::move(target_block_id),
                  on_ui_done = std::move(on_ui_done)]() mutable {
        bool refreshed = false;
        OAuthLoginResult ref_res;
        if (req.profile.auth_mode == "oauth" &&
            !req.profile.oauth_refresh_token.empty() &&
            req.profile.oauth_expires_at > 0 &&
            static_cast<int64_t>(std::time(nullptr)) + 120 >= req.profile.oauth_expires_at) {
            ref_res = OAuthClient::refresh_oauth_token_sync(req.profile);
            if (ref_res.ok) {
                req.profile.oauth_access_token = ref_res.access_token;
                req.profile.oauth_refresh_token = ref_res.refresh_token;
                req.profile.oauth_expires_at = ref_res.expires_at;
                refreshed = true;
            }
        }

        std::mutex buf_mu;
        std::string pending_text;
        std::string pending_reason;
        auto last_flush = std::chrono::steady_clock::now();

        auto flush_deltas = [&](bool force) {
            std::string t_chunk;
            std::string r_chunk;
            {
                std::lock_guard<std::mutex> lk(buf_mu);
                auto now = std::chrono::steady_clock::now();
                if (!force && (now - last_flush) < std::chrono::milliseconds(45)) {
                    return;
                }
                if (pending_text.empty() && pending_reason.empty()) return;
                t_chunk.swap(pending_text);
                r_chunk.swap(pending_reason);
                last_flush = now;
            }
            if (!alive->load() || !dispatch_ui_) return;
            dispatch_ui_([this, alive, stream_kind, target_block_id, model = req.profile.model,
                          t_chunk = std::move(t_chunk), r_chunk = std::move(r_chunk)]() {
                if (!alive->load()) return;
                JsonValue ev = JsonValue::object();
                ev["type"] = "ai_stream_delta";
                ev["taskKind"] = stream_kind;
                ev["blockId"] = target_block_id;
                ev["model"] = model;
                ev["textDelta"] = t_chunk;
                ev["reasoningDelta"] = r_chunk;
                ev["reset"] = false;
                post_json_obj(ev);
            });
        };

        ChatCompletionResult res = AiClient::chat_stream_sync(req, [&](const StreamDelta& d) {
            {
                std::lock_guard<std::mutex> lk(buf_mu);
                pending_text += d.text_delta;
                pending_reason += d.reasoning_delta;
            }
            flush_deltas(false);
        });
        flush_deltas(true);

        if (!alive->load() || !dispatch_ui_) return;
        dispatch_ui_([this, alive, cancel_tok, refreshed, ref_res, prof = req.profile,
                      task_type = std::move(task_type), res = std::move(res),
                      on_ui_done = std::move(on_ui_done)]() mutable {
            if (!alive->load()) return;
            if (active_ai_cancel_ == cancel_tok) {
                active_ai_cancel_.reset();
            }
            if (refreshed && provider_profiles_.count(prof.provider)) {
                auto& dst = provider_profiles_[prof.provider];
                dst.oauth_access_token = ref_res.access_token;
                dst.oauth_refresh_token = ref_res.refresh_token;
                dst.oauth_expires_at = ref_res.expires_at;
                save_app_config();
            }
            if (res.usage.usage_present) {
                usage_tracker_.record(prof.provider, prof.model, task_type, res.usage);
            }
            if (on_ui_done) on_ui_done(std::move(res));
        });
    });
}

void AppBackend::start_generate_block(const std::string& block_id, bool continue_from_human) {
    if (ai_busy_) {
        push_toast("AI 正在处理中，请稍候或点击停止...", true);
        return;
    }

    auto bit = project_.blocks.find(block_id);
    if (bit == project_.blocks.end()) {
        push_toast("未找到目标故事块", true);
        return;
    }
    if (continue_from_human && StoryBlock::is_blank_text(bit->second.human_content)) {
        push_toast("请先在人工撰写区输入开篇或已有正文，再让 AI 承接续写", true);
        return;
    }

    CompileOptions opts;
    opts.max_upstream_depth = 12;
    opts.max_context_tokens = active_profile().max_context_tokens;
    opts.upstream_tail_chars = project_.ai_config.upstream_tail_chars;
    opts.continue_from_human = continue_from_human;
    auto ctx = ContextCompiler::compile_for_block(project_, block_id, opts);
    if (ctx.dynamic_user_prompt.empty() && ctx.user_prompt.empty()) {
        push_toast("未找到目标故事块", true);
        return;
    }

    const std::string stream_kind = continue_from_human ? "continue_human" : "generate";
    const std::string task_name = continue_from_human ? "承接人工续写" : "续写正文";

    ai_busy_ = true;
    ai_task_kind_ = stream_kind;
    ai_target_block_id_ = block_id;
    push_full_state();

    ChatCompletionRequest req;
    req.profile = active_profile();
    req.cacheable_context = ctx.cacheable_context;
    req.messages = {
        {"system", ctx.system_prompt},
        {"user", ctx.dynamic_user_prompt.empty() ? ctx.user_prompt : ctx.dynamic_user_prompt},
    };

    const uint64_t epoch = project_epoch_;
    execute_stream_with_refresh(
        std::move(req),
        task_name,
        stream_kind,
        block_id,
        [this, block_id, epoch, continue_from_human](ChatCompletionResult res) {
            if (epoch != project_epoch_) {
                ai_busy_ = false;
                ai_task_kind_.clear();
                ai_target_block_id_.clear();
                push_full_state();
                return;
            }
            auto it = project_.blocks.find(block_id);
            if (it == project_.blocks.end()) {
                ai_busy_ = false;
                ai_task_kind_.clear();
                ai_target_block_id_.clear();
                push_full_state();
                return;
            }

            if (continue_from_human) {
                ai_busy_ = false;
                ai_task_kind_.clear();
                ai_target_block_id_.clear();
                if (!trim_str(res.content).empty()) {
                    const std::string& cur_h = it->second.human_content;
                    std::string sep = StoryBlock::is_blank_text(cur_h)
                                          ? ""
                                          : (cur_h.back() == '\n' ? "\n" : "\n\n");
                    BlockCandidate cand;
                    cand.block_id = block_id;
                    cand.mode = "continue_human";
                    cand.target_field = "human_content";
                    cand.old_content = cur_h;
                    cand.old_selection.clear();
                    cand.new_selection = res.content;
                    cand.candidate_content = cur_h + sep + res.content;
                    cand.reasoning = res.reasoning_content;
                    cand.partial_cancelled = res.cancelled || !res.ok;
                    pending_candidates_[block_id] = std::move(cand);
                    push_full_state();
                    if (res.cancelled) {
                        push_toast("已停止续写，已将部分续写片段保留为人工区候选稿", false);
                    } else if (!res.ok) {
                        push_toast("续写中断（已保留部分候选片段）：" + res.error_message, true);
                    } else {
                        push_toast("已生成承接人工正文的续写候选稿，请在 Diff 对比后决定追加或存入 AI 区", false);
                    }
                } else {
                    push_full_state();
                    push_toast(res.error_message.empty() ? "已停止承接续写" : res.error_message, !res.cancelled);
                }
                return;
            }

            if (res.cancelled || !res.ok) {
                ai_busy_ = false;
                ai_task_kind_.clear();
                ai_target_block_id_.clear();
                if (!trim_str(res.content).empty()) {
                    BlockCandidate cand;
                    cand.block_id = block_id;
                    cand.mode = "generate";
                    cand.target_field = "content";
                    cand.old_content = it->second.content;
                    cand.candidate_content = res.content;
                    cand.reasoning = res.reasoning_content;
                    cand.partial_cancelled = true;
                    pending_candidates_[block_id] = std::move(cand);
                    push_full_state();
                    push_toast(
                        res.cancelled
                            ? "已停止生成，已将当前部分输出保留为候选稿供对比"
                            : ("生成中断（已保留部分候选稿）：" + res.error_message),
                        !res.cancelled);
                } else {
                    push_full_state();
                    push_toast(res.error_message.empty() ? "已停止生成" : res.error_message, !res.cancelled);
                }
                return;
            }

            // 原文非空时绝不盲覆盖：写入非破坏性候选稿供 Diff 对比后决定采纳/追加/放弃（AI 永远不直接覆盖人工区）
            if (!trim_str(it->second.content).empty()) {
                ai_busy_ = false;
                ai_task_kind_.clear();
                ai_target_block_id_.clear();
                BlockCandidate cand;
                cand.block_id = block_id;
                cand.mode = "generate";
                cand.target_field = "content";
                cand.old_content = it->second.content;
                cand.candidate_content = res.content;
                cand.reasoning = res.reasoning_content;
                pending_candidates_[block_id] = std::move(cand);
                push_full_state();
                push_toast("新稿已流式生成为 AI 区候选稿（人工稿与原 AI 稿均已保护），请对比后采纳或放弃", false);
                return;
            }

            push_undo_snapshot("AI 续写「" + it->second.title + "」");
            it->second.content = res.content;
            pending_candidates_.erase(block_id);
            it->second.last_reasoning = trim_str(res.reasoning_content).empty() ? "" : res.reasoning_content;
            set_dirty(true);
            if (active_provider_ == "doubao_web" && !summary_config_.enabled) {
                ai_busy_ = false;
                ai_task_kind_.clear();
                ai_target_block_id_.clear();
                push_full_state();
                push_toast("豆包网页正文已写入（如需自动写简述，可点「AI 生成简述」或在设置中指定轻量 API 模型）", false);
                return;
            }
            push_full_state();
            push_toast("AI 正文已生成，正在使用轻量配置自动回写 AI 简述...", false);

            start_generate_summary(block_id, true);
        });
}

void AppBackend::start_rewrite_selection(
    const std::string& block_id,
    const std::string& before_text,
    const std::string& selected_text,
    const std::string& after_text,
    const std::string& mode,
    const std::string& instruction,
    const std::string& target_field) {
    if (ai_busy_) {
        push_toast("AI 正在处理中，请稍候或点击停止...", true);
        return;
    }
    if (!project_.blocks.count(block_id)) {
        push_toast("未找到目标故事块", true);
        return;
    }
    if (trim_str(selected_text).empty()) {
        push_toast("请先在正文中划选要改写/扩写的片段", true);
        return;
    }

    const std::string tf = (target_field == "human_content") ? "human_content" : "content";
    auto ctx = ContextCompiler::build_rewrite_prompt(
        project_, block_id, before_text, selected_text, after_text, mode, instruction);

    ai_busy_ = true;
    ai_task_kind_ = "rewrite";
    ai_target_block_id_ = block_id;
    push_full_state();

    ChatCompletionRequest req;
    req.profile = active_profile();
    req.cacheable_context = ctx.cacheable_context;
    req.messages = {
        {"system", ctx.system_prompt},
        {"user", ctx.dynamic_user_prompt},
    };

    const uint64_t epoch = project_epoch_;
    execute_stream_with_refresh(
        std::move(req),
        "划词局部改写",
        "rewrite",
        block_id,
        [this, block_id, epoch, before_text, selected_text, after_text, mode, instruction, tf](ChatCompletionResult res) {
            ai_busy_ = false;
            ai_task_kind_.clear();
            ai_target_block_id_.clear();
            if (epoch != project_epoch_ || !project_.blocks.count(block_id)) {
                push_full_state();
                return;
            }
            const auto& cur_blk = project_.blocks.at(block_id);
            if ((res.ok || !trim_str(res.content).empty())) {
                BlockCandidate cand;
                cand.block_id = block_id;
                cand.mode = "rewrite_selection";
                cand.target_field = tf;
                cand.old_content = (tf == "human_content") ? cur_blk.human_content : cur_blk.content;
                cand.old_selection = selected_text;
                cand.new_selection = res.content;
                cand.candidate_content = before_text + res.content + after_text;
                cand.reasoning = res.reasoning_content;
                cand.instruction = !trim_str(instruction).empty() ? instruction : mode;
                cand.partial_cancelled = !res.ok;
                pending_candidates_[block_id] = std::move(cand);
                push_full_state();
                push_toast(
                    res.ok ? "划词局部改写完成，请在 Diff 对比后决定替换原选段"
                           : "已停止局部改写，已保留当前输出作为候选结果",
                    !res.ok && !res.cancelled);
                return;
            }
            push_full_state();
            push_toast(res.error_message.empty() ? "已取消局部改写" : res.error_message, !res.cancelled);
        });
}

bool AppBackend::accept_candidate(
    const std::string& block_id,
    const std::string& apply_mode,
    bool auto_summary,
    const std::string& target_field_override) {
    auto cit = pending_candidates_.find(block_id);
    auto bit = project_.blocks.find(block_id);
    if (cit == pending_candidates_.end() || bit == project_.blocks.end()) {
        push_toast("当前没有待审阅的候选稿", true);
        return false;
    }
    BlockCandidate cand = cit->second;
    std::string tf = !target_field_override.empty() ? target_field_override : cand.target_field;
    tf = (tf == "human_content") ? "human_content" : "content";
    const bool to_human = (tf == "human_content");

    std::string undo_title = to_human ? "采纳到人工撰写区「" : "采纳到 AI 正文区「";
    if (cand.mode == "rewrite_selection") {
        undo_title = to_human ? "采纳划词改写(人工区)「" : "采纳划词改写(AI区)「";
    } else if (cand.mode == "continue_human") {
        undo_title = to_human ? "追加 AI 续写到人工区「" : "保存续写片段到 AI 区「";
    }
    push_undo_snapshot(undo_title + bit->second.title + "」");

    std::string& dst = to_human ? bit->second.human_content : bit->second.content;
    if (cand.mode == "continue_human") {
        if (!to_human) {
            if (apply_mode == "append" && !StoryBlock::is_blank_text(dst)) {
                if (dst.back() != '\n') dst += "\n\n";
                dst += cand.new_selection;
            } else {
                dst = cand.new_selection;
            }
        } else {
            dst = cand.candidate_content;
        }
    } else if (cand.mode != "rewrite_selection" && apply_mode == "append") {
        if (!StoryBlock::is_blank_text(dst) && dst.back() != '\n') {
            dst += "\n\n";
        }
        dst += cand.candidate_content;
    } else {
        dst = cand.candidate_content;
    }

    pending_candidates_.erase(block_id);
    if (!trim_str(cand.reasoning).empty()) {
        bit->second.last_reasoning = cand.reasoning;
    }
    set_dirty(true);
    push_full_state();

    if (auto_summary && !ai_busy_) {
        push_toast(to_human ? "已更新人工撰写区，正在更新 AI 简述..." : "已更新 AI 正文区，正在更新 AI 简述...", false);
        start_generate_summary(block_id, true);
    } else {
        push_toast(
            to_human ? "已写入人工撰写区（可用 Ctrl+Z 撤销）" : "已写入 AI 正文区（可用 Ctrl+Z 撤销）",
            false);
    }
    return true;
}

bool AppBackend::discard_candidate(const std::string& block_id) {
    if (pending_candidates_.erase(block_id) == 0) return false;
    push_full_state();
    push_toast("已放弃候选稿，保留原有正文", false);
    return true;
}

void AppBackend::start_generate_summary(const std::string& block_id, bool triggered_after_write) {
    auto it = project_.blocks.find(block_id);
    if (it == project_.blocks.end() || StoryBlock::is_blank_text(it->second.effective_content())) {
        if (triggered_after_write) {
            ai_busy_ = false;
            ai_task_kind_.clear();
            ai_target_block_id_.clear();
            push_full_state();
        } else {
            push_toast("当前块正文为空（人工区与 AI 区均无内容），无法生成简述", true);
        }
        return;
    }

    if (!triggered_after_write && ai_busy_) {
        push_toast("AI 正在处理中，请稍候...", true);
        return;
    }

    ai_busy_ = true;
    ai_task_kind_ = "summary";
    ai_target_block_id_ = block_id;
    push_full_state();

    ChatCompletionRequest req;
    req.profile = resolve_summary_profile();
    req.max_output_tokens = 384;
    req.messages = {
        {"system", "你是精准的剧情摘要助手，只输出简洁客观的剧情简述正文，不要多余寒暄或标题。"},
        {"user", ContextCompiler::build_summary_prompt(it->second)},
    };

    const std::string used_model = req.profile.model;
    const uint64_t epoch = project_epoch_;
    execute_stream_with_refresh(
        std::move(req),
        "自动简述",
        "summary",
        block_id,
        [this, block_id, epoch, used_model](ChatCompletionResult res) {
            ai_busy_ = false;
            ai_task_kind_.clear();
            ai_target_block_id_.clear();
            if (epoch != project_epoch_) {
                push_full_state();
                return;
            }
            if (!res.ok) {
                push_full_state();
                push_toast(
                    res.cancelled ? "已停止生成简述" : ("简述生成失败：" + res.error_message),
                    !res.cancelled);
                return;
            }
            bool had_human_sum = false;
            auto bit = project_.blocks.find(block_id);
            if (bit != project_.blocks.end()) {
                push_undo_snapshot("AI 回写剧情简述「" + bit->second.title + "」");
                bit->second.summary = trim_str(res.content);
                had_human_sum = !StoryBlock::is_blank_text(bit->second.human_summary);
                set_dirty(true);
            }
            push_full_state();
            if (had_human_sum) {
                push_toast("已写入 AI 简述区（人工总结已完整保留 · " + used_model + "）", false);
            } else {
                push_toast("已自动回写 AI 简述（" + used_model + "）", false);
            }
        });
}

std::string AppBackend::extract_actions_json_from_reply(const std::string& reply) {
    size_t search_from = 0;
    std::string last_valid_json;
    while (true) {
        size_t start = reply.find("```", search_from);
        if (start == std::string::npos) break;
        size_t line_end = reply.find('\n', start);
        if (line_end == std::string::npos) break;
        size_t end = reply.find("```", line_end + 1);
        if (end == std::string::npos) break;
        std::string inner = trim_str(reply.substr(line_end + 1, end - (line_end + 1)));
        search_from = end + 3;
        if (inner.empty() || (inner[0] != '{' && inner[0] != '[')) continue;
        try {
            JsonValue parsed = JsonValue::parse(inner);
            if (parsed.is_object() && parsed.contains("actions") && parsed.at_or_null("actions").is_array()) {
                last_valid_json = parsed.dump(2);
            } else if (parsed.is_object() && parsed.contains("action")) {
                JsonValue wrap = JsonValue::object();
                JsonValue arr = JsonValue::array();
                arr.push_back(parsed);
                wrap["actions"] = std::move(arr);
                last_valid_json = wrap.dump(2);
            } else if (parsed.is_array()) {
                JsonValue wrap = JsonValue::object();
                wrap["actions"] = parsed;
                last_valid_json = wrap.dump(2);
            }
        } catch (...) {
        }
    }
    return last_valid_json;
}

bool AppBackend::apply_actions_json(const std::string& actions_json, std::string* report_out) {
    try {
        JsonValue doc = JsonValue::parse(strip_markdown_fence(actions_json));
        JsonValue actions = JsonValue::array();
        if (doc.is_object() && doc.contains("actions") && doc.at_or_null("actions").is_array()) {
            actions = doc.at_or_null("actions");
        } else if (doc.is_object() && doc.contains("action")) {
            actions.push_back(doc);
        } else if (doc.is_array()) {
            actions = doc;
        } else {
            if (report_out) *report_out = "未识别到有效的动作数组";
            return false;
        }

        NovelProject before = project_;
        std::string prev_sel = selected_block_id_;
        std::string prev_parent = current_parent_id_;

        int applied_cnt = 0;
        std::string last_created_block;
        for (const auto& act : actions.as_array()) {
            std::string op = act.at_or_null("action").as_string();
            if (op == "create_block") {
                std::string new_id = create_block_from_json(act);
                last_created_block = new_id;
                std::string connect_from = act.at_or_null("connect_from_id").as_string(
                    act.at_or_null("connectFromId").as_string());
                if (!connect_from.empty() && project_.blocks.count(connect_from)) {
                    JsonValue e = JsonValue::object();
                    e["domain"] = "story_line";
                    e["sourceId"] = connect_from;
                    e["targetId"] = new_id;
                    e["label"] = act.at_or_null("edge_label").as_string("AI 剧情衔接");
                    e["color"] = act.at_or_null("edge_color").as_string("#38BDF8");
                    e["directed"] = true;
                    create_edge_from_json(e);
                }
                ++applied_cnt;
            } else if (op == "update_block") {
                if (update_block_from_json(act)) ++applied_cnt;
            } else if (op == "connect_blocks" || op == "create_edge") {
                JsonValue e = act;
                if (!e.contains("domain")) e["domain"] = "story_line";
                if (!create_edge_from_json(e).empty()) ++applied_cnt;
            } else if (op == "delete_edge") {
                std::string eid = act.at_or_null("edge_id").as_string(act.at_or_null("id").as_string());
                if (delete_edge_by_id(eid)) ++applied_cnt;
            } else if (op == "create_character") {
                if (!create_character_from_json(act).empty()) ++applied_cnt;
            } else if (op == "create_location") {
                if (!create_location_from_json(act).empty()) ++applied_cnt;
            } else if (op == "create_setting") {
                if (!create_setting_from_json(act).empty()) ++applied_cnt;
            } else if (op == "update_setting") {
                if (update_setting_from_json(act)) ++applied_cnt;
            } else if (op == "delete_setting") {
                std::string sid = act.at_or_null("setting_id").as_string(act.at_or_null("id").as_string());
                if (delete_setting_by_id(sid)) ++applied_cnt;
            }
        }

        if (applied_cnt == 0) {
            if (report_out) *report_out = "动作列表为空或引用 ID 不存在";
            return false;
        }

        // 将批处理前的工程压入撤销栈（一次 AI 调线整体可 Ctrl+Z 回退）
        NovelProject after = std::move(project_);
        std::string next_sel = !last_created_block.empty() ? last_created_block : selected_block_id_;
        project_ = std::move(before);
        selected_block_id_ = std::move(prev_sel);
        current_parent_id_ = std::move(prev_parent);
        push_undo_snapshot("AI 故事线调线 (" + std::to_string(applied_cnt) + "项)");
        project_ = std::move(after);
        selected_block_id_ = std::move(next_sel);
        sync_project_ai_config();
        set_dirty(true);

        if (report_out) {
            *report_out = "已应用 " + std::to_string(applied_cnt) + " 项图谱调整到画布";
        }
        return true;
    } catch (const std::exception& ex) {
        if (report_out) *report_out = std::string("动作 JSON 解析失败：") + ex.what();
        return false;
    }
}

void AppBackend::start_review_block(const std::string& block_id) {
    auto it = project_.blocks.find(block_id);
    if (it == project_.blocks.end()) {
        push_toast("请先选中一个故事块再进行审稿挑刺", true);
        return;
    }
    if (ai_busy_) {
        push_toast("已有 AI 任务运行中，请等待完成或先点击停止", true);
        return;
    }
    const auto& blk = it->second;
    if (StoryBlock::is_blank_text(blk.effective_content()) && StoryBlock::is_blank_text(blk.prompt)) {
        push_toast("当前块尚无正文或创作指令，暂无法审稿", true);
        return;
    }

    chat_history_.push_back({"user", "🔍 对故事块「" + blk.title + "」进行只读连贯性审稿与伏笔检查（绝不修改原稿）", "", "", false});
    ai_busy_ = true;
    ai_task_kind_ = "chat";
    ai_target_block_id_ = block_id;
    push_full_state();

    CompileOptions opts;
    opts.max_context_tokens = project_.ai_config.max_context_tokens;
    auto compiled = ContextCompiler::compile_for_review(project_, block_id, opts);

    ChatCompletionRequest req;
    req.profile = active_profile();
    req.cacheable_context = compiled.cacheable_context;
    req.messages.push_back({"system", compiled.system_prompt});
    req.messages.push_back({"user", compiled.dynamic_user_prompt.empty() ? compiled.user_prompt : compiled.dynamic_user_prompt});

    const uint64_t epoch = project_epoch_;
    const std::string blk_title = blk.title;
    execute_stream_with_refresh(
        std::move(req),
        "审稿挑刺：" + blk_title,
        "chat",
        "",
        [this, epoch, blk_title](ChatCompletionResult res) {
            ai_busy_ = false;
            ai_task_kind_.clear();
            ai_target_block_id_.clear();
            if (epoch != project_epoch_) {
                push_full_state();
                return;
            }
            if (res.cancelled) {
                if (!trim_str(res.content).empty() || !trim_str(res.reasoning_content).empty()) {
                    UiChatEntry entry;
                    entry.role = "assistant";
                    entry.text = res.content + "\n\n（已手动停止审稿）";
                    entry.reasoning = res.reasoning_content;
                    chat_history_.push_back(std::move(entry));
                }
                push_full_state();
                push_toast("已停止审稿挑刺", false);
                return;
            }
            if (!res.ok) {
                push_full_state();
                push_toast(res.error_message, true);
                return;
            }
            UiChatEntry entry;
            entry.role = "assistant";
            entry.text = "### 🔍 审稿报告 · " + blk_title + "\n\n" + res.content;
            entry.reasoning = res.reasoning_content;
            chat_history_.push_back(std::move(entry));
            push_full_state();
            push_toast("「" + blk_title + "」审稿挑刺完成（只读报告，未改动正文）", false);
        });
}

void AppBackend::start_chat(const std::string& user_message, bool auto_apply) {
    if (trim_str(user_message).empty()) return;
    if (ai_busy_) {
        push_toast("AI 正在思考上一条消息，请稍候...", true);
        return;
    }

    chat_history_.push_back({"user", user_message, "", "", false});
    ai_busy_ = true;
    ai_task_kind_ = "chat";
    ai_target_block_id_.clear();
    push_full_state();

    std::string sys =
        "你是 StoryGraph Studio 的长篇小说策划与剧情顾问。你可以与作者讨论故事线、伏笔、人物动机、地点路线与时间线矛盾，"
        "也可以顺着人物、地点、时间线帮助查找或梳理线索。\n"
        "当作者明确需要你调整故事线、建块、改块、连线、加人物、加地点或加物件/世界观设定时，请在回答末尾附带一个 ```json ... ``` 代码块，格式为：\n"
        "{\"actions\":[\n"
        "  {\"action\":\"create_block\",\"title\":\"新块标题\",\"parent_id\":\"\",\"prompt\":\"创作指令\",\"timeline_label\":\"时间\",\"timeline_order\":30,\"connect_from_id\":\"上游块ID\",\"edge_label\":\"故事线名\",\"edge_color\":\"#38BDF8\"},\n"
        "  {\"action\":\"connect_blocks\",\"source_id\":\"块A\",\"target_id\":\"块B\",\"label\":\"线名\",\"color\":\"#38BDF8\",\"directed\":true},\n"
        "  {\"action\":\"update_block\",\"block_id\":\"块ID\",\"prompt\":\"更新后的指令\"},\n"
        "  {\"action\":\"create_setting\",\"kind\":\"item\",\"name\":\"物件名\",\"category\":\"关键道具\",\"function_summary\":\"核心功能\",\"holder_ids\":[\"人物ID\"],\"description\":\"详细物件设定\"}\n"
        "]}\n"
        "如果只是普通讨论、线索查找或头脑风暴，不要强行输出 JSON。";

    std::string bounded_ctx = ContextCompiler::build_chat_context(
        project_, selected_block_id_, project_.ai_config.max_chat_context_tokens);

    ChatCompletionRequest req;
    req.profile = active_profile();
    req.cacheable_context = bounded_ctx;
    req.messages.push_back({"system", sys});
    size_t start_idx = (chat_history_.size() > 10) ? (chat_history_.size() - 10) : 0;
    for (size_t i = start_idx; i < chat_history_.size(); ++i) {
        req.messages.push_back({chat_history_[i].role, chat_history_[i].text});
    }

    const uint64_t epoch = project_epoch_;
    execute_stream_with_refresh(
        std::move(req),
        "剧情讨论",
        "chat",
        "",
        [this, epoch, auto_apply](ChatCompletionResult res) {
            ai_busy_ = false;
            ai_task_kind_.clear();
            ai_target_block_id_.clear();
            if (epoch != project_epoch_) {
                push_full_state();
                return;
            }
            if (res.cancelled) {
                if (!trim_str(res.content).empty() || !trim_str(res.reasoning_content).empty()) {
                    UiChatEntry entry;
                    entry.role = "assistant";
                    entry.text = res.content + "\n\n（已手动停止生成）";
                    entry.reasoning = res.reasoning_content;
                    chat_history_.push_back(std::move(entry));
                }
                push_full_state();
                push_toast("已停止剧情讨论生成", false);
                return;
            }
            if (!res.ok) {
                push_full_state();
                push_toast(res.error_message, true);
                return;
            }

            std::string actions_json = extract_actions_json_from_reply(res.content);
            UiChatEntry entry;
            entry.role = "assistant";
            entry.text = res.content;
            entry.reasoning = res.reasoning_content;
            entry.actions_json = actions_json;

            if (auto_apply && !actions_json.empty()) {
                std::string report;
                if (apply_actions_json(actions_json, &report)) {
                    entry.applied = true;
                    push_toast("自动调线：" + report, false);
                } else {
                    push_toast(report, true);
                }
            }
            chat_history_.push_back(std::move(entry));
            push_full_state();
        });
}

} // namespace storygraph::win32
