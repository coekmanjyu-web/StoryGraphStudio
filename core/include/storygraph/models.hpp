#pragma once

#include <map>
#include <string>
#include <vector>

namespace storygraph {

struct Vec2 {
    double x = 0.0;
    double y = 0.0;
};

enum class EdgeDomain {
    StoryLine,      // 故事线连线（块 -> 块）
    CharacterRel,   // 人物关系链（人物 -> 人物）
    LocationRoute   // 地点路线/归属（地点 -> 地点）
};

inline std::string to_string(EdgeDomain d) {
    switch (d) {
        case EdgeDomain::StoryLine: return "story_line";
        case EdgeDomain::CharacterRel: return "character_rel";
        case EdgeDomain::LocationRoute: return "location_route";
    }
    return "story_line";
}

inline EdgeDomain edge_domain_from_string(const std::string& s) {
    if (s == "character_rel") return EdgeDomain::CharacterRel;
    if (s == "location_route") return EdgeDomain::LocationRoute;
    return EdgeDomain::StoryLine;
}

// 无限层级嵌套的故事块：章节 -> 场景 -> 节拍 -> 任意子块
struct StoryBlock {
    std::string id;
    std::string parent_id;                // 为空表示顶层章节大块
    std::vector<std::string> children_ids;// 子块顺序列表（用于导出和嵌套展开）

    std::string title;
    std::string prompt;                   // 作者写给 AI 的创作指令（支持 @block_id:full 指定读取原文细节）
    std::string content;                  // AI 生成/草稿正文区（支持 AI 与人工双轨对照）
    std::string summary;                  // AI 每次生成后自动回写的剧情简述
    std::string human_content;            // 人工撰写区正文 / 精修终稿（AI 永不自动覆盖）
    std::string human_summary;            // 人工总结编写区 / 核心伏笔锚点（AI 永不自动覆盖）
    std::string content_mode = "human_first";  // "human_first" | "ai_first" | "merge"
    std::string summary_mode = "human_first";  // "human_first" | "ai_first" | "merge"
    std::string last_reasoning;           // 最近一次 AI 生成思考过程（随工程保存，不导出/不入上下文）

    static bool is_blank_text(const std::string& s) {
        return s.find_first_not_of(" \t\r\n") == std::string::npos;
    }

    static std::string normalize_hybrid_mode(const std::string& mode) {
        if (mode == "ai_first" || mode == "merge") return mode;
        return "human_first";
    }

    // 根据混用策略解析对外生效的最终正文（用于上下文注入、下游衔接与导出）
    std::string effective_content() const {
        const bool has_h = !is_blank_text(human_content);
        const bool has_a = !is_blank_text(content);
        if (content_mode == "ai_first") {
            return has_a ? content : human_content;
        }
        if (content_mode == "merge") {
            if (has_h && has_a) {
                return human_content + (human_content.back() == '\n' ? "\n" : "\n\n") + content;
            }
            return has_h ? human_content : content;
        }
        return has_h ? human_content : content;
    }

    // 根据混用策略解析对外生效的剧情简述（用于上游故事线传递与导出）
    std::string effective_summary() const {
        const bool has_h = !is_blank_text(human_summary);
        const bool has_a = !is_blank_text(summary);
        if (summary_mode == "ai_first") {
            return has_a ? summary : human_summary;
        }
        if (summary_mode == "merge") {
            if (has_h && has_a) {
                return "【人工总结】" + human_summary + "\n【AI 简述】" + summary;
            }
            return has_h ? human_summary : summary;
        }
        return has_h ? human_summary : summary;
    }

    std::string authoring_badge() const {
        const bool has_h = !is_blank_text(human_content);
        const bool has_a = !is_blank_text(content);
        if (has_h && has_a) return "hybrid";
        if (has_h) return "human";
        if (has_a) return "ai";
        return "empty";
    }

    // 关联维度：人物、地点、时间
    std::vector<std::string> character_ids;
    std::vector<std::string> setting_ids; // 关联的物件设定及其他世界观设定 ID 列表
    std::string location_id;
    std::string timeline_label;           // 人类可读时间标签，如 "新历302年·冬夜"
    int timeline_order = 0;               // 用于按时间线排序和回溯

    // 画布几何与样式
    Vec2 pos{0.0, 0.0};
    Vec2 size{280.0, 170.0};
    std::string accent_color = "#6366F1";
    int order_index = 0;
};

// 多色自由连线：支持自定义贝塞尔控制点与鼠标悬停线名
struct GraphEdge {
    std::string id;
    EdgeDomain domain = EdgeDomain::StoryLine;
    std::string source_id;
    std::string target_id;

    std::string label;                    // 悬停显示的线名，如 "主线·复仇"、"伏笔·玉佩"、"师徒"
    std::string color = "#38BDF8";        // 自由线颜色
    bool directed = true;

    // 可选自由贝塞尔控制点偏移（用于用户手动拖拽弯曲自由线）
    Vec2 ctrl1_offset{80.0, 0.0};
    Vec2 ctrl2_offset{-80.0, 0.0};
};

// 人物实体（支持关系链视图）
struct Character {
    std::string id;
    std::string name;
    std::string role;                     // 如 "主角"、"反派"、"导师"
    std::string profile;                  // 外貌、性格、动机、核心秘密
    std::string accent_color = "#10B981";
    Vec2 pos{0.0, 0.0};                   // 人物关系画布坐标
};

// 地点实体（支持可缩放 2D 版图坐标表示）
struct Location {
    std::string id;
    std::string name;
    std::string parent_region_id;         // 所属大区域，可选
    std::string description;              // 地理特征、势力、氛围
    Vec2 map_coord{0.0, 0.0};             // 版图中的相对 2D 坐标
    double map_radius = 60.0;             // 版图展示半径/势力范围
    std::string region_color = "#F59E0B";
};

// 物件设定及其他世界观设定（存储特殊物件的功能、持有者、物件设定，以及其他规则/势力/体系设定）
struct LoreSetting {
    std::string id;
    std::string kind = "item";            // "item" (物件设定) | "foreshadow" (伏笔账本) | "other" (其他设定)
    std::string name;                     // 物件名 / 伏笔标题 / 设定名称
    std::string category;                 // 分类，如 "关键道具"、"主线伏笔"、"世界规则"、"势力组织"
    std::string status = "open";          // 伏笔状态："open" (未回收) | "resolved" (已回收)
    std::string function_summary;         // 核心功能 / 伏笔触发条件 / 规则摘要
    std::vector<std::string> holder_ids;  // 持有者 / 关联人物 ID 列表（关联 Character）
    std::string holder_notes;             // 持有者补充说明 / 埋设章节与流转记录
    std::string location_id;              // 所在/关联地点 ID（可选，关联 Location）
    std::string description;              // 详细物件设定 / 伏笔真相与回收计划 / 世界观正文
    std::string accent_color = "#14B8A6"; // 主题色
    int order_index = 0;

    static std::string normalize_kind(const std::string& k) {
        if (k == "other") return "other";
        if (k == "foreshadow") return "foreshadow";
        return "item";
    }

    static std::string normalize_status(const std::string& s) {
        return (s == "resolved") ? "resolved" : "open";
    }
};

// AI API 配置（原生支持 DeepSeek / Gemini / Claude / Qwen / OpenAI / Ollama / Custom）
struct AiConfig {
    std::string provider = "deepseek";
    std::string auth_mode = "api_key";    // "api_key" | "oauth" | "account_login"
    std::string base_url = "https://api.deepseek.com/v1";
    std::string api_key;
    std::string model = "deepseek-flash";
    std::string thinking_level = "auto";  // "off" | "auto" | "low" | "medium" | "high" | "max"
    double temperature = 0.8;
    int max_context_tokens = 12000;
    int upstream_tail_chars = 600;        // 自动附带紧邻上游块末尾字符数（0=关闭）
    int max_chat_context_tokens = 8000;   // AI 讨论视图上下文预算上限
};

// 完整小说工程
struct NovelProject {
    std::string project_id;
    std::string title = "未命名小说";
    std::string author;
    std::string global_style_prompt;      // 全局文风、视角、禁词设定

    std::map<std::string, StoryBlock> blocks;
    std::map<std::string, GraphEdge> edges;
    std::map<std::string, Character> characters;
    std::map<std::string, Location> locations;
    std::map<std::string, LoreSetting> settings;
    AiConfig ai_config;

    std::vector<std::string> root_block_ids() const {
        std::vector<std::string> roots;
        for (const auto& [id, blk] : blocks) {
            if (blk.parent_id.empty()) roots.push_back(id);
        }
        return roots;
    }
};

} // namespace storygraph
