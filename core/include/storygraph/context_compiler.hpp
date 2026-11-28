#pragma once

#include "storygraph/models.hpp"
#include <string>
#include <vector>

namespace storygraph {

struct CompileOptions {
    int max_upstream_depth = 12;
    int max_context_tokens = 12000;   // <= 0 表示不裁剪
    int upstream_tail_chars = 600;    // 0 表示关闭自动衔接前文末尾
    bool include_sibling_prev_tail = true;
    bool continue_from_human = false; // true 时优先附带当前块人工撰写区末尾供 AI 紧贴续写
};

struct CompiledContext {
    std::string system_prompt;
    std::string cacheable_context;                 // 稳定背景前缀（上级章、人物关系、地点、上游简述），适合前缀缓存
    std::string dynamic_user_prompt;               // 每次变动的尾部（紧邻前文衔接、@原文细节、当前块创作指令）
    std::string user_prompt;                       // 兼容字段：cacheable_context + "\n" + dynamic_user_prompt
    std::vector<std::string> upstream_summary_ids; // 实际保留的上游简述块（按远->近排序）
    std::vector<std::string> dropped_upstream_ids; // 因预算上限被裁剪掉的上游块
    std::vector<std::string> full_detail_ids;      // 作者在 Prompt 中显式要求读取原文的块
    std::string tail_excerpt_block_id;             // 自动衔接的前一块 ID
    int tail_excerpt_chars = 0;
    int estimated_tokens = 0;
    int token_budget = 0;
    bool truncated = false;
    bool cycle_detected = false;
};

struct TraceHit {
    std::string block_id;
    std::string title;
    std::string timeline_label;
    int timeline_order = 0;
    std::string summary;
};

// 核心上下文编译器：
// 1. 沿 StoryLine 连线向前回溯（防环），默认仅提取上游简述（Summary）并按 max_context_tokens 近优先裁剪
// 2. 自动抽取紧邻上游块（或前一个兄弟块）末尾数百字原文，保证场景切换文风与动作连贯
// 3. 解析当前块 Prompt 中的 @block_id:full 或 @块标题:原文，按需注入完整原文细节
// 4. 分离稳定可缓存前缀 (cacheable_context) 与动态指令 (dynamic_user_prompt) 以提高缓存命中率
// 5. 支持划词局部改写上下文、按预算裁剪的 AI 对话上下文，以及人物/地点/时间线回溯
class ContextCompiler {
public:
    static CompiledContext compile_for_block(
        const NovelProject& project,
        const std::string& block_id,
        const CompileOptions& opts);

    static CompiledContext compile_for_block(
        const NovelProject& project,
        const std::string& block_id,
        int max_upstream_depth = 12);

    static CompiledContext build_rewrite_prompt(
        const NovelProject& project,
        const std::string& block_id,
        const std::string& before_text,
        const std::string& selected_text,
        const std::string& after_text,
        const std::string& mode,
        const std::string& custom_instruction = "");

    static std::string build_summary_prompt(const StoryBlock& block);

    // 只读审稿/连续性挑刺上下文（对照人物设定、物件持有者、未回收伏笔账本与前文简述查穿帮/OOC）
    static CompiledContext compile_for_review(
        const NovelProject& project,
        const std::string& block_id,
        const CompileOptions& opts = CompileOptions{});

    // 为 AI 对话与自动调线生成按预算裁剪的工程上下文（优先当前选中块及其邻接/同人同地关联块）
    static std::string build_chat_context(
        const NovelProject& project,
        const std::string& selected_block_id = "",
        int max_tokens = 8000);

    // 多维度线索查找
    static std::vector<TraceHit> trace_by_character(const NovelProject& project, const std::string& character_id);
    static std::vector<TraceHit> trace_by_location(const NovelProject& project, const std::string& location_id);
    static std::vector<TraceHit> trace_by_setting(const NovelProject& project, const std::string& setting_id);
    static std::vector<TraceHit> trace_by_timeline(const NovelProject& project, int min_order = -1000000, int max_order = 1000000);

    // UTF-8 安全字符截取与 Token 估算
    static std::string utf8_head_chars(const std::string& s, int max_chars, int* actual_chars = nullptr);
    static std::string utf8_tail_chars(const std::string& s, int max_chars, int* actual_chars = nullptr);
    static bool is_valid_utf8(const std::string& s);
    static int estimate_tokens(const std::string& utf8_text);
};

} // namespace storygraph
