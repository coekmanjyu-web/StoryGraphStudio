#include "storygraph/context_compiler.hpp"

#include <algorithm>
#include <queue>
#include <set>
#include <sstream>
#include <unordered_map>

namespace storygraph {
namespace {

// 解析 Prompt 中的 @block_id:full 或 @块标题:原文 引用指令
std::vector<std::string> parse_full_detail_refs(const NovelProject& project, const std::string& prompt) {
    std::vector<std::string> refs;
    std::set<std::string> seen;

    auto is_delim = [&](size_t idx) -> bool {
        char c = prompt[idx];
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == ',' || c == ';' || c == ')' || c == ']') {
            return true;
        }
        // 常见中文标点 UTF-8 (，。；、）】)
        if (idx + 2 < prompt.size()) {
            const std::string tri = prompt.substr(idx, 3);
            if (tri == "，" || tri == "。" || tri == "；" || tri == "、" || tri == "）" || tri == "】") {
                return true;
            }
        }
        return false;
    };

    size_t pos = 0;
    while ((pos = prompt.find('@', pos)) != std::string::npos) {
        size_t start = pos + 1;

        // 优先尝试已知块 ID 或块标题前缀匹配（支持标题中包含空格）
        std::string matched_id;
        size_t matched_end = 0;
        for (const auto& [id, blk] : project.blocks) {
            for (const std::string& key : {id, blk.title}) {
                if (key.empty()) continue;
                for (const std::string& suffix : {std::string(":full"), std::string(":原文")}) {
                    std::string pattern = key + suffix;
                    if (start + pattern.size() <= prompt.size() &&
                        prompt.compare(start, pattern.size(), pattern) == 0) {
                        size_t candidate_end = start + pattern.size();
                        if (candidate_end >= matched_end) {
                            matched_end = candidate_end;
                            matched_id = id;
                        }
                    }
                }
            }
        }
        if (!matched_id.empty()) {
            if (seen.insert(matched_id).second) refs.push_back(matched_id);
            pos = matched_end;
            continue;
        }

        size_t end = start;
        while (end < prompt.size() && !is_delim(end)) {
            ++end;
        }
        std::string token = prompt.substr(start, end - start);
        pos = (end > start) ? end : start;

        std::string target_key;
        if (token.size() > 5 && token.compare(token.size() - 5, 5, ":full") == 0) {
            target_key = token.substr(0, token.size() - 5);
        } else if (token.size() > 7 && token.compare(token.size() - 7, 7, ":原文") == 0) {
            target_key = token.substr(0, token.size() - 7);
        } else {
            continue;
        }

        if (project.blocks.count(target_key)) {
            if (seen.insert(target_key).second) refs.push_back(target_key);
        } else {
            for (const auto& [id, blk] : project.blocks) {
                if (blk.title == target_key) {
                    if (seen.insert(id).second) refs.push_back(id);
                    break;
                }
            }
        }
    }
    return refs;
}

std::string fit_section_to_token_budget(const std::string& text, int token_budget, bool* was_truncated) {
    if (token_budget <= 0) {
        if (!text.empty() && was_truncated) *was_truncated = true;
        return "";
    }
    if (ContextCompiler::estimate_tokens(text) <= token_budget) {
        return text;
    }
    if (was_truncated) *was_truncated = true;
    static const char* kSuffix = "\n...[因上下文预算上限已截断]\n";
    int suffix_tokens = ContextCompiler::estimate_tokens(kSuffix);
    if (token_budget <= suffix_tokens + 6) {
        return "";
    }
    int allowed_tokens = token_budget - suffix_tokens;
    // 先按字数近似收窄，再逐步缩短直到严格满足 Token 预算
    int char_limit = std::max(1, allowed_tokens * 2);
    int actual = 0;
    std::string head = ContextCompiler::utf8_head_chars(text, char_limit, &actual);
    while (!head.empty() && ContextCompiler::estimate_tokens(head + kSuffix) > token_budget) {
        char_limit = std::max(1, (actual * 3) / 4);
        if (char_limit == actual) --char_limit;
        if (char_limit <= 0) {
            head.clear();
            break;
        }
        head = ContextCompiler::utf8_head_chars(text, char_limit, &actual);
    }
    if (head.empty()) return "";
    return head + kSuffix;
}

std::string format_parent_section(const NovelProject& project, const StoryBlock& target) {
    if (target.parent_id.empty()) return "";
    auto pit = project.blocks.find(target.parent_id);
    if (pit == project.blocks.end()) return "";
    std::ostringstream oss;
    oss << "【所属上级章节】" << pit->second.title;
    std::string psum = pit->second.effective_summary();
    if (!StoryBlock::is_blank_text(psum)) oss << " — " << psum;
    oss << "\n\n";
    return oss.str();
}

std::string build_block_mention_haystack(const StoryBlock& target) {
    std::string h;
    h.reserve(target.title.size() + target.prompt.size() + target.content.size() +
              target.human_content.size() + target.summary.size() + target.human_summary.size() + 16);
    h += target.title; h.push_back('\n');
    h += target.prompt; h.push_back('\n');
    h += target.content; h.push_back('\n');
    h += target.human_content; h.push_back('\n');
    h += target.summary; h.push_back('\n');
    h += target.human_summary;
    return h;
}

bool name_mentioned_in_haystack(const std::string& haystack, const std::string& raw_name) {
    size_t b = raw_name.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return false;
    size_t e = raw_name.find_last_not_of(" \t\r\n");
    std::string name = raw_name.substr(b, e - b + 1);
    size_t cp_count = 0;
    for (unsigned char c : name) {
        if ((c & 0xC0) != 0x80) ++cp_count;
    }
    if (cp_count < 2) return false;
    return haystack.find(name) != std::string::npos;
}

std::vector<std::string> collect_effective_character_ids(
    const NovelProject& project,
    const StoryBlock& target,
    std::set<std::string>* auto_mentioned_out = nullptr) {
    std::vector<std::string> ordered;
    std::set<std::string> seen;
    for (const auto& cid : target.character_ids) {
        if (project.characters.count(cid) && seen.insert(cid).second) {
            ordered.push_back(cid);
        }
    }
    const std::string hay = build_block_mention_haystack(target);
    for (const auto& [cid, ch] : project.characters) {
        if (seen.count(cid)) continue;
        if (name_mentioned_in_haystack(hay, ch.name)) {
            seen.insert(cid);
            ordered.push_back(cid);
            if (auto_mentioned_out) auto_mentioned_out->insert(cid);
        }
    }
    return ordered;
}

std::string format_open_foreshadowings_section(const NovelProject& project) {
    std::vector<const LoreSetting*> opens;
    for (const auto& [sid, st] : project.settings) {
        if (LoreSetting::normalize_kind(st.kind) == "foreshadow" &&
            LoreSetting::normalize_status(st.status) != "resolved") {
            opens.push_back(&st);
        }
    }
    if (opens.empty()) return "";
    std::sort(opens.begin(), opens.end(), [](const LoreSetting* a, const LoreSetting* b) {
        if (a->order_index != b->order_index) return a->order_index < b->order_index;
        return a->id < b->id;
    });
    std::ostringstream oss;
    oss << "【全书未回收伏笔账本（跨百章防遗忘；如与本块有关可自然呼应，切勿擅自吃书或违背既定线索）】\n";
    for (const auto* st : opens) {
        oss << "- [未回收伏笔";
        if (!st->category.empty()) oss << "·" << st->category;
        oss << "] " << st->name;
        if (!st->holder_notes.empty()) oss << " | 埋设/备注：" << st->holder_notes;
        if (!st->function_summary.empty()) oss << " | 线索要点：" << st->function_summary;
        if (!st->description.empty()) oss << " | 详情：" << st->description;
        oss << "\n";
    }
    oss << "\n";
    return oss.str();
}

std::string format_characters_section(const NovelProject& project, const StoryBlock& target) {
    std::set<std::string> auto_chars;
    auto char_ids = collect_effective_character_ids(project, target, &auto_chars);
    if (char_ids.empty()) return "";
    std::ostringstream oss;
    oss << "【本情节参与人物与关系】\n";
    std::set<std::string> char_set(char_ids.begin(), char_ids.end());
    for (const auto& cid : char_ids) {
        auto cit = project.characters.find(cid);
        if (cit == project.characters.end()) continue;
        oss << "- " << cit->second.name << (auto_chars.count(cid) ? " [自动提及]" : "")
            << "（" << cit->second.role << "）：" << cit->second.profile << "\n";
    }
    for (const auto& [eid, edge] : project.edges) {
        if (edge.domain == EdgeDomain::CharacterRel &&
            char_set.count(edge.source_id) && char_set.count(edge.target_id)) {
            auto sit = project.characters.find(edge.source_id);
            auto dit = project.characters.find(edge.target_id);
            if (sit == project.characters.end() || dit == project.characters.end()) continue;
            oss << "  * 关系链：" << sit->second.name << (edge.directed ? " -> " : " <-> ") << dit->second.name
                << " [" << edge.label << "]\n";
        }
    }
    oss << "\n";
    return oss.str();
}

std::string format_location_section(const NovelProject& project, const StoryBlock& target) {
    std::vector<std::pair<std::string, bool>> loc_ids;
    std::set<std::string> seen;
    if (!target.location_id.empty() && project.locations.count(target.location_id)) {
        seen.insert(target.location_id);
        loc_ids.push_back({target.location_id, false});
    }
    const std::string hay = build_block_mention_haystack(target);
    for (const auto& [lid, loc] : project.locations) {
        if (seen.count(lid)) continue;
        if (name_mentioned_in_haystack(hay, loc.name)) {
            seen.insert(lid);
            loc_ids.push_back({lid, true});
        }
    }
    if (loc_ids.empty()) return "";
    std::ostringstream oss;
    for (const auto& [lid, is_auto] : loc_ids) {
        auto lit = project.locations.find(lid);
        if (lit == project.locations.end()) continue;
        oss << (is_auto ? "【提及地点 [自动提及]】" : "【发生地点】") << lit->second.name
            << "（版图坐标：" << lit->second.map_coord.x << ", " << lit->second.map_coord.y << "）："
            << lit->second.description << "\n";
        if (!is_auto) {
            for (const auto& [eid, edge] : project.edges) {
                if (edge.domain == EdgeDomain::LocationRoute &&
                    (edge.source_id == lid || edge.target_id == lid)) {
                    std::string other_id = (edge.source_id == lid) ? edge.target_id : edge.source_id;
                    auto oit = project.locations.find(other_id);
                    if (oit != project.locations.end()) {
                        oss << "  * 邻近路线：" << oit->second.name << "（" << edge.label << "）\n";
                    }
                }
            }
        }
    }
    oss << "\n";
    return oss.str();
}

std::string format_holder_names(const NovelProject& project, const LoreSetting& st) {
    std::ostringstream oss;
    bool first = true;
    for (const auto& hid : st.holder_ids) {
        auto cit = project.characters.find(hid);
        if (cit == project.characters.end()) continue;
        if (!first) oss << "、";
        oss << cit->second.name;
        first = false;
    }
    if (!st.holder_notes.empty()) {
        if (!first) oss << "（" << st.holder_notes << "）";
        else oss << st.holder_notes;
    }
    return oss.str();
}

std::string format_settings_section(const NovelProject& project, const StoryBlock& target) {
    if (project.settings.empty()) return "";
    std::vector<const LoreSetting*> selected;
    std::set<std::string> seen;

    // 1. 显式关联到当前故事块的物件与设定
    for (const auto& sid : target.setting_ids) {
        auto sit = project.settings.find(sid);
        if (sit != project.settings.end() && seen.insert(sid).second) {
            selected.push_back(&sit->second);
        }
    }

    // 2. 自动带入本块参与/提及人物所持有的特殊物件（避免作者漏勾）
    auto eff_chars = collect_effective_character_ids(project, target);
    if (!eff_chars.empty()) {
        std::set<std::string> char_set(eff_chars.begin(), eff_chars.end());
        for (const auto& [sid, st] : project.settings) {
            if (seen.count(sid)) continue;
            if (LoreSetting::normalize_kind(st.kind) != "item") continue;
            for (const auto& hid : st.holder_ids) {
                if (char_set.count(hid)) {
                    seen.insert(sid);
                    selected.push_back(&st);
                    break;
                }
            }
        }
    }

    // 3. Codex 自动提及识别：扫描当前块文本中出现的物件/设定名并自动注入
    std::set<std::string> auto_mentioned_settings;
    const std::string hay = build_block_mention_haystack(target);
    for (const auto& [sid, st] : project.settings) {
        if (seen.count(sid)) continue;
        if (LoreSetting::normalize_kind(st.kind) == "foreshadow") continue;
        if (name_mentioned_in_haystack(hay, st.name)) {
            seen.insert(sid);
            auto_mentioned_settings.insert(sid);
            selected.push_back(&st);
        }
    }

    if (selected.empty()) return "";
    std::ostringstream oss;
    oss << "【本情节相关物件与其他设定（仅供一致性参考；仅在本块创作指令明确涉及或剧情自然需要时才出场，切勿强行提前塞入或透支后续底牌）】\n";
    for (const auto* st : selected) {
        bool is_item = (LoreSetting::normalize_kind(st->kind) == "item");
        oss << "- [" << (is_item ? "物件" : "设定");
        if (!st->category.empty()) oss << "·" << st->category;
        oss << "] " << st->name << (auto_mentioned_settings.count(st->id) ? " [自动提及]" : "");
        std::string holders = format_holder_names(project, *st);
        if (!holders.empty()) oss << " | " << (is_item ? "持有者" : "关联人物") << "：" << holders;
        if (!st->location_id.empty()) {
            auto lit = project.locations.find(st->location_id);
            if (lit != project.locations.end()) oss << " | 所在/关联地点：" << lit->second.name;
        }
        oss << "\n";
        if (!st->function_summary.empty()) {
            oss << "  * 核心功能/规则：" << st->function_summary << "\n";
        }
        if (!st->description.empty()) {
            oss << "  * 详细设定：" << st->description << "\n";
        }
    }
    oss << "\n";
    return oss.str();
}

std::string format_subsequent_siblings_boundary(const NovelProject& project, const StoryBlock& target) {
    if (target.parent_id.empty()) return "";
    std::vector<const StoryBlock*> siblings;
    auto pit = project.blocks.find(target.parent_id);
    if (pit != project.blocks.end() && !pit->second.children_ids.empty()) {
        for (const auto& cid : pit->second.children_ids) {
            auto cit = project.blocks.find(cid);
            if (cit != project.blocks.end()) siblings.push_back(&cit->second);
        }
    } else {
        for (const auto& [id, blk] : project.blocks) {
            if (blk.parent_id == target.parent_id) siblings.push_back(&blk);
        }
        std::sort(siblings.begin(), siblings.end(), [](const StoryBlock* a, const StoryBlock* b) {
            if (a->order_index != b->order_index) return a->order_index < b->order_index;
            if (a->timeline_order != b->timeline_order) return a->timeline_order < b->timeline_order;
            return a->id < b->id;
        });
    }

    size_t self_idx = siblings.size();
    for (size_t i = 0; i < siblings.size(); ++i) {
        if (siblings[i]->id == target.id) {
            self_idx = i;
            break;
        }
    }
    if (self_idx + 1 >= siblings.size()) return "";

    std::ostringstream oss;
    oss << "【剧情边界红线（以下属于本章节的后续场景，本块严禁提前写出、剧透或提前收束其核心事件）】\n";
    int shown = 0;
    for (size_t i = self_idx + 1; i < siblings.size() && shown < 4; ++i) {
        const StoryBlock* nxt = siblings[i];
        oss << "- 后续场景 [" << nxt->id << "] " << nxt->title;
        std::string sum = nxt->effective_summary();
        if (!StoryBlock::is_blank_text(sum)) {
            oss << "：" << ContextCompiler::utf8_head_chars(sum, 90);
        }
        oss << "\n";
        ++shown;
    }
    oss << "\n";
    return oss.str();
}

} // namespace

std::string ContextCompiler::utf8_head_chars(const std::string& s, int max_chars, int* actual_chars) {
    if (max_chars <= 0 || s.empty()) {
        if (actual_chars) *actual_chars = 0;
        return "";
    }
    size_t i = 0;
    int count = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if ((c & 0xC0) != 0x80) {
            if (count >= max_chars) break;
            ++count;
        }
        ++i;
    }
    if (actual_chars) *actual_chars = count;
    return s.substr(0, i);
}

std::string ContextCompiler::utf8_tail_chars(const std::string& s, int max_chars, int* actual_chars) {
    if (max_chars <= 0 || s.empty()) {
        if (actual_chars) *actual_chars = 0;
        return "";
    }
    size_t i = s.size();
    int count = 0;
    while (i > 0 && count < max_chars) {
        --i;
        if ((static_cast<unsigned char>(s[i]) & 0xC0) != 0x80) {
            ++count;
        }
    }
    while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) {
        ++i;
    }
    if (actual_chars) *actual_chars = count;
    return s.substr(i);
}

bool ContextCompiler::is_valid_utf8(const std::string& s) {
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t len = 0;
        if (c <= 0x7F) {
            len = 1;
        } else if ((c & 0xE0) == 0xC0) {
            if (c < 0xC2) return false;
            len = 2;
        } else if ((c & 0xF0) == 0xE0) {
            len = 3;
        } else if ((c & 0xF8) == 0xF0) {
            if (c > 0xF4) return false;
            len = 4;
        } else {
            return false;
        }
        if (i + len > s.size()) return false;
        for (size_t k = 1; k < len; ++k) {
            if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return false;
        }
        i += len;
    }
    return true;
}

int ContextCompiler::estimate_tokens(const std::string& utf8_text) {
    // 经验估算：UTF-8 中文约 3 字节 = 1 汉字 ≈ 0.7~1.0 token，英文约 4 字节 ≈ 1 token
    // 按字节数 / 3 向上取整作为安全保守估计
    return static_cast<int>((utf8_text.size() + 2) / 3);
}

CompiledContext ContextCompiler::compile_for_block(
    const NovelProject& project,
    const std::string& block_id,
    int max_upstream_depth) {
    CompileOptions opts;
    opts.max_upstream_depth = max_upstream_depth;
    opts.max_context_tokens = project.ai_config.max_context_tokens;
    opts.upstream_tail_chars = project.ai_config.upstream_tail_chars;
    return compile_for_block(project, block_id, opts);
}

CompiledContext ContextCompiler::compile_for_block(
    const NovelProject& project,
    const std::string& block_id,
    const CompileOptions& opts) {
    CompiledContext result;
    result.token_budget = opts.max_context_tokens;

    auto target_it = project.blocks.find(block_id);
    if (target_it == project.blocks.end()) {
        return result;
    }
    const StoryBlock& target = target_it->second;

    // 1. 构建反向邻接表（只追踪 StoryLine 连线）
    std::unordered_map<std::string, std::vector<std::pair<std::string, std::string>>> incoming;
    for (const auto& [eid, edge] : project.edges) {
        if (edge.domain == EdgeDomain::StoryLine) {
            incoming[edge.target_id].push_back({edge.source_id, edge.label});
        }
    }

    // 2. BFS 向前回溯上游块链，同时检测环路
    std::set<std::string> visited;
    visited.insert(block_id);
    std::queue<std::pair<std::string, int>> q;
    q.push({block_id, 0});

    struct UpstreamItem {
        std::string id;
        int depth;
        std::string via_edge_label;
    };
    std::vector<UpstreamItem> upstream;

    while (!q.empty()) {
        auto [curr, depth] = q.front();
        q.pop();
        if (depth >= opts.max_upstream_depth) continue;

        auto inc_it = incoming.find(curr);
        if (inc_it == incoming.end()) continue;
        for (const auto& [src, label] : inc_it->second) {
            if (src == block_id) {
                result.cycle_detected = true;
                continue;
            }
            if (visited.insert(src).second) {
                upstream.push_back({src, depth + 1, label});
                q.push({src, depth + 1});
            }
        }
    }

    // 距离越远的越早发生，按 depth 降序排（远 -> 近），便于 AI 顺着时间/因果推进阅读
    std::sort(upstream.begin(), upstream.end(), [](const UpstreamItem& a, const UpstreamItem& b) {
        if (a.depth != b.depth) return a.depth > b.depth;
        return a.id < b.id;
    });

    // 3. 解析作者在 Prompt 中显式要求读取完整原文的块
    result.full_detail_ids = parse_full_detail_refs(project, target.prompt);
    std::set<std::string> full_set(result.full_detail_ids.begin(), result.full_detail_ids.end());

    // 4. 组装必选核心：System Prompt + 当前块指令
    {
        std::ostringstream sys;
        sys << "你是专业长篇小说创作助手，正在协作编写《" << project.title << "》。\n";
        if (!project.global_style_prompt.empty()) {
            sys << "【全局写作要求与铁律（全书必须严格遵守）】\n" << project.global_style_prompt << "\n";
        }
        sys << "【核心约束】严格依据下方提供的上游故事线简述、紧邻前文末尾衔接、指定原文细节、人物关系、地点设定与物件/世界观设定进行续写，禁止擅自吃设定、引入未提及的关键反转，或越界提前写出后续场景的剧情。\n";
        result.system_prompt = sys.str();
    }

    std::string current_sec;
    {
        std::ostringstream cur;
        cur << "【当前待编写块】" << target.title;
        if (!target.timeline_label.empty()) cur << " | 时间：" << target.timeline_label;
        cur << "\n【作者创作指令】\n" << target.prompt << "\n";
        std::string boundary_sec = format_subsequent_siblings_boundary(project, target);
        if (!boundary_sec.empty()) {
            cur << "\n" << boundary_sec;
        }
        current_sec = cur.str();
    }

    // 5. 选择紧邻前一块的末尾衔接原文（排除已在 @full_detail_ids 中的块，避免重复注入）
    std::string tail_cand_id;
    if (opts.upstream_tail_chars > 0) {
        const StoryBlock* best_up = nullptr;
        for (const auto& item : upstream) {
            if (item.depth != 1) continue;
            if (full_set.count(item.id)) continue;
            auto bit = project.blocks.find(item.id);
            if (bit == project.blocks.end() || StoryBlock::is_blank_text(bit->second.effective_content())) continue;
            if (!best_up ||
                bit->second.timeline_order > best_up->timeline_order ||
                (bit->second.timeline_order == best_up->timeline_order &&
                 (bit->second.order_index > best_up->order_index ||
                  (bit->second.order_index == best_up->order_index && bit->second.id > best_up->id)))) {
                best_up = &bit->second;
            }
        }
        if (best_up) {
            tail_cand_id = best_up->id;
        } else if (opts.include_sibling_prev_tail) {
            std::vector<const StoryBlock*> siblings;
            for (const auto& [id, blk] : project.blocks) {
                if (blk.parent_id == target.parent_id) siblings.push_back(&blk);
            }
            std::sort(siblings.begin(), siblings.end(), [](const StoryBlock* a, const StoryBlock* b) {
                if (a->order_index != b->order_index) return a->order_index < b->order_index;
                if (a->timeline_order != b->timeline_order) return a->timeline_order < b->timeline_order;
                return a->id < b->id;
            });
            for (size_t i = 0; i < siblings.size(); ++i) {
                if (siblings[i]->id == target.id) {
                    for (size_t k = i; k > 0; --k) {
                        const StoryBlock* prev = siblings[k - 1];
                        if (!StoryBlock::is_blank_text(prev->effective_content()) && !full_set.count(prev->id)) {
                            tail_cand_id = prev->id;
                            break;
                        }
                    }
                    break;
                }
            }
        }
    }

    // 6. 准备各可选上下文模块，并在 max_context_tokens > 0 时按优先级预算分配
    const bool enforce_budget = (opts.max_context_tokens > 0);
    int mandatory_tokens = estimate_tokens(result.system_prompt) + estimate_tokens(current_sec) + 8;
    int rem = enforce_budget ? std::max(0, opts.max_context_tokens - mandatory_tokens) : 100000000;

    std::string human_draft_sec;
    auto fit_human_draft = [&](int& budget_rem) {
        if (StoryBlock::is_blank_text(target.human_content)) return;
        const int draft_chars = opts.continue_from_human
                                    ? std::max(opts.upstream_tail_chars, 1200)
                                    : 600;
        const std::string hdr_label =
            opts.continue_from_human
                ? "【作者已在人工撰写区写好的本块既有正文（请紧贴末尾自然续写，保持文风与视角一致，切勿重复已写段落）】\n"
                : "【本块人工撰写区既有草稿（供参考作者设定的基调与细节）】\n";
        std::string cand = hdr_label + utf8_tail_chars(target.human_content, draft_chars) + "\n\n";
        int t = estimate_tokens(cand);
        if (!enforce_budget || t <= budget_rem) {
            human_draft_sec = std::move(cand);
            if (enforce_budget) budget_rem -= t;
            return;
        }
        std::string trimmed = fit_section_to_token_budget(cand, budget_rem, &result.truncated);
        if (!trimmed.empty()) {
            human_draft_sec = std::move(trimmed);
            budget_rem -= estimate_tokens(human_draft_sec);
        } else {
            result.truncated = true;
        }
    };

    if (opts.continue_from_human) {
        fit_human_draft(rem);
    }

    // 6a. 优先级 1：紧邻前文末尾衔接（进入 dynamic_user_prompt）
    std::string tail_sec;
    if (!tail_cand_id.empty()) {
        const auto& tb = project.blocks.at(tail_cand_id);
        const std::string tb_content = tb.effective_content();
        int req_chars = opts.upstream_tail_chars;
        auto make_tail_block = [&](int char_lim, int* out_chars) {
            std::string excerpt = utf8_tail_chars(tb_content, char_lim, out_chars);
            std::ostringstream ts;
            ts << "【紧邻前文末尾衔接（用于文风与动作连贯）】[" << tb.id << "] " << tb.title << " 末尾片段：\n"
               << excerpt << "\n\n";
            return ts.str();
        };

        int actual_chars = 0;
        std::string candidate = make_tail_block(req_chars, &actual_chars);
        int t = estimate_tokens(candidate);
        if (!enforce_budget || t <= rem) {
            tail_sec = std::move(candidate);
            result.tail_excerpt_block_id = tail_cand_id;
            result.tail_excerpt_chars = actual_chars;
            rem -= t;
        } else if (rem > 40) {
            int hdr_tokens = estimate_tokens("【紧邻前文末尾衔接（用于文风与动作连贯）" + tb.title + "】\n\n") + 12;
            int avail_tokens = rem - hdr_tokens;
            if (avail_tokens > 20) {
                int shrink_chars = std::max(40, (req_chars * avail_tokens) / std::max(1, t));
                candidate = make_tail_block(shrink_chars, &actual_chars);
                while (actual_chars > 30 && estimate_tokens(candidate) > rem) {
                    shrink_chars = (actual_chars * 3) / 4;
                    candidate = make_tail_block(shrink_chars, &actual_chars);
                }
                if (estimate_tokens(candidate) <= rem && actual_chars > 0) {
                    tail_sec = std::move(candidate);
                    result.tail_excerpt_block_id = tail_cand_id;
                    result.tail_excerpt_chars = actual_chars;
                    result.truncated = true;
                    rem -= estimate_tokens(tail_sec);
                } else {
                    result.truncated = true;
                }
            } else {
                result.truncated = true;
            }
        } else {
            result.truncated = true;
        }
    }

    if (!opts.continue_from_human) {
        fit_human_draft(rem);
    }

    // 6b. 优先级 2：稳定世界背景（上级章节、参与人物与关系、地点与邻近路线、物件与其他设定 -> 进入 cacheable_context）
    std::string cache_world_sec;
    for (const std::string& raw_sec : {
             format_open_foreshadowings_section(project),
             format_parent_section(project, target),
             format_characters_section(project, target),
             format_location_section(project, target),
             format_settings_section(project, target),
         }) {
        if (raw_sec.empty()) continue;
        if (!enforce_budget) {
            cache_world_sec += raw_sec;
            continue;
        }
        int t = estimate_tokens(raw_sec);
        if (t <= rem) {
            cache_world_sec += raw_sec;
            rem -= t;
        } else if (rem > 36) {
            std::string trimmed = fit_section_to_token_budget(raw_sec, rem, &result.truncated);
            if (!trimmed.empty()) {
                cache_world_sec += trimmed;
                rem -= estimate_tokens(trimmed);
            }
        } else {
            result.truncated = true;
        }
    }

    // 6c. 优先级 3：作者显式指定读取的完整原文（@block_id:full -> 进入 dynamic_user_prompt）
    std::string full_sec;
    if (!result.full_detail_ids.empty()) {
        std::ostringstream fs;
        fs << "【作者指定参考的完整原文细节】\n";
        int hdr_t = estimate_tokens(fs.str());
        if (!enforce_budget || rem > hdr_t + 20) {
            if (enforce_budget) rem -= hdr_t;
            bool any_added = false;
            for (const auto& fid : result.full_detail_ids) {
                auto bit = project.blocks.find(fid);
                if (bit == project.blocks.end()) continue;
                std::ostringstream item;
                item << ">>> 块 [" << bit->second.id << "] " << bit->second.title << " 原文：\n"
                     << bit->second.effective_content() << "\n\n";
                std::string s = item.str();
                int t = estimate_tokens(s);
                if (!enforce_budget || t <= rem) {
                    fs << s;
                    rem -= t;
                    any_added = true;
                } else {
                    std::string trimmed = fit_section_to_token_budget(s, rem, &result.truncated);
                    if (!trimmed.empty()) {
                        fs << trimmed << "\n";
                        rem -= estimate_tokens(trimmed + "\n");
                        any_added = true;
                    } else {
                        result.truncated = true;
                    }
                    break;
                }
            }
            if (any_added) {
                full_sec = fs.str();
            }
        } else {
            result.truncated = true;
        }
    }

    // 6d. 优先级 4：上游故事线简述（按近优先原则淘汰最远历史块，保留的按远->近因果顺序列入 cacheable_context）
    std::string upstream_sec;
    if (!upstream.empty()) {
        std::vector<std::string> formatted_lines(upstream.size());
        std::vector<int> line_tokens(upstream.size(), 0);
        for (size_t idx = 0; idx < upstream.size(); ++idx) {
            const auto& item = upstream[idx];
            auto bit = project.blocks.find(item.id);
            if (bit == project.blocks.end()) continue;
            std::ostringstream line;
            line << "- [" << bit->second.id << "] " << bit->second.title;
            if (!item.via_edge_label.empty()) line << "（经由线：" << item.via_edge_label << "）";
            if (!bit->second.timeline_label.empty()) line << " [" << bit->second.timeline_label << "]";
            std::string usum = bit->second.effective_summary();
            line << "：" << (StoryBlock::is_blank_text(usum) ? "（尚无简述）" : usum) << "\n";
            formatted_lines[idx] = line.str();
            line_tokens[idx] = estimate_tokens(formatted_lines[idx]);
        }

        // 近优先排序索引：depth 越小越近，同 depth 则 timeline_order 越大越近
        std::vector<size_t> priority_order(upstream.size());
        for (size_t i = 0; i < upstream.size(); ++i) priority_order[i] = i;
        std::sort(priority_order.begin(), priority_order.end(), [&](size_t ia, size_t ib) {
            if (upstream[ia].depth != upstream[ib].depth) {
                return upstream[ia].depth < upstream[ib].depth;
            }
            auto ba = project.blocks.find(upstream[ia].id);
            auto bb = project.blocks.find(upstream[ib].id);
            int ta = (ba != project.blocks.end()) ? ba->second.timeline_order : 0;
            int tb = (bb != project.blocks.end()) ? bb->second.timeline_order : 0;
            if (ta != tb) return ta > tb;
            return upstream[ia].id > upstream[ib].id;
        });

        std::vector<bool> keep(upstream.size(), false);
        const int header_overhead = estimate_tokens("【上游故事线简述（按因果推进顺序）】\n（另有 999 个更早的上游块因 max_context_tokens 预算限制已省略）\n\n");
        int up_rem = enforce_budget ? std::max(0, rem - header_overhead) : 100000000;

        for (size_t idx : priority_order) {
            if (formatted_lines[idx].empty()) continue;
            if (!enforce_budget || line_tokens[idx] <= up_rem) {
                keep[idx] = true;
                up_rem -= line_tokens[idx];
            } else {
                result.dropped_upstream_ids.push_back(upstream[idx].id);
                result.truncated = true;
            }
        }

        std::ostringstream uss;
        size_t kept_count = 0;
        for (size_t i = 0; i < upstream.size(); ++i) {
            if (keep[i]) ++kept_count;
        }
        if (kept_count > 0 || !result.dropped_upstream_ids.empty()) {
            uss << "【上游故事线简述（按因果推进顺序）】\n";
            if (!result.dropped_upstream_ids.empty()) {
                uss << "（另有 " << result.dropped_upstream_ids.size()
                    << " 个更早的上游块因 max_context_tokens 预算限制已省略）\n";
            }
            for (size_t i = 0; i < upstream.size(); ++i) {
                if (!keep[i]) continue;
                result.upstream_summary_ids.push_back(upstream[i].id);
                uss << formatted_lines[i];
            }
            uss << "\n";
            upstream_sec = uss.str();
        }
    }

    // 7. 组装分离的可缓存前缀与动态尾部，同时填充兼容字段 user_prompt
    result.cacheable_context = cache_world_sec + upstream_sec;
    result.dynamic_user_prompt = tail_sec + full_sec + current_sec + human_draft_sec;

    if (!result.cacheable_context.empty() && !result.dynamic_user_prompt.empty()) {
        result.user_prompt = result.cacheable_context + result.dynamic_user_prompt;
    } else {
        result.user_prompt = result.cacheable_context.empty() ? result.dynamic_user_prompt : result.cacheable_context;
    }

    result.estimated_tokens =
        estimate_tokens(result.system_prompt) +
        estimate_tokens(result.cacheable_context) +
        estimate_tokens(result.dynamic_user_prompt);
    return result;
}

CompiledContext ContextCompiler::build_rewrite_prompt(
    const NovelProject& project,
    const std::string& block_id,
    const std::string& before_text,
    const std::string& selected_text,
    const std::string& after_text,
    const std::string& mode,
    const std::string& custom_instruction) {
    CompiledContext result;
    std::ostringstream sys;
    sys << "你是专业长篇小说精修助手，正在协助修改《" << project.title << "》中的局部片段。\n";
    if (!project.global_style_prompt.empty()) {
        sys << "【全局写作要求与铁律（全书必须严格遵守）】\n" << project.global_style_prompt << "\n";
    }
    sys << "【输出铁律】\n"
        << "1. 你只能输出用于直接替换【待局部处理的选中原文】的新正文片段。\n"
        << "2. 严禁重复前文衔接或后文衔接内容，严禁输出「修改说明」、标题、引号包裹或 Markdown 代码块围栏。\n"
        << "3. 必须与前后文保持人称、时态、语气、情绪节奏与设定完全一致。\n";
    result.system_prompt = sys.str();

    std::ostringstream cache_ss;
    auto bit = project.blocks.find(block_id);
    if (bit != project.blocks.end()) {
        const auto& b = bit->second;
        cache_ss << format_open_foreshadowings_section(project)
                 << format_parent_section(project, b)
                 << format_characters_section(project, b)
                 << format_location_section(project, b)
                 << format_settings_section(project, b);
        cache_ss << "【所在故事块】" << b.title;
        if (!b.timeline_label.empty()) cache_ss << " | 时间：" << b.timeline_label;
        cache_ss << "\n";
        std::string bsum = b.effective_summary();
        if (!StoryBlock::is_blank_text(bsum)) cache_ss << "【本块简述】" << bsum << "\n";
        if (!b.prompt.empty()) cache_ss << "【本块创作指令】" << b.prompt << "\n";
        cache_ss << "\n";
    }
    result.cacheable_context = cache_ss.str();

    std::string mode_desc;
    if (mode == "expand") {
        mode_desc = "对选中原文进行深度扩写：补充感官细节、动作微表情、心理活动与环境氛围，但保持既有剧情事实与节奏不跑偏。";
    } else if (mode == "polish") {
        mode_desc = "对选中原文进行文风润色：打磨用词准确性、句式张力与画面感，尽量保留原有信息量与篇幅比例。";
    } else if (mode == "condense") {
        mode_desc = "对选中原文进行节奏精简：去掉冗余修饰，保留核心动作、台词与信息点，使叙事更干净利落。";
    } else if (mode == "custom" && !custom_instruction.empty()) {
        mode_desc = custom_instruction;
    } else {
        mode_desc = "保留核心剧情指向的前提下，重写选中原文，使表达更生动自然、冲突更明确。";
    }
    if (mode != "custom" && !custom_instruction.empty()) {
        mode_desc += "\n补充要求：" + custom_instruction;
    }

    std::string before_tail = utf8_tail_chars(before_text, 400);
    std::string after_head = utf8_head_chars(after_text, 400);

    std::ostringstream dyn;
    if (!before_tail.empty()) {
        dyn << "【选中部分之前的前文衔接（仅供参考，勿重复输出）】\n" << before_tail << "\n\n";
    }
    dyn << "【待局部处理的选中原文（请仅输出其替换稿）】\n" << selected_text << "\n\n";
    if (!after_head.empty()) {
        dyn << "【选中部分之后的后文衔接（仅供参考，勿重复输出）】\n" << after_head << "\n\n";
    }
    dyn << "【修改要求】\n" << mode_desc << "\n";
    result.dynamic_user_prompt = dyn.str();

    result.user_prompt = result.cacheable_context + result.dynamic_user_prompt;
    result.estimated_tokens =
        estimate_tokens(result.system_prompt) +
        estimate_tokens(result.cacheable_context) +
        estimate_tokens(result.dynamic_user_prompt);
    return result;
}

std::string ContextCompiler::build_summary_prompt(const StoryBlock& block) {
    std::ostringstream oss;
    oss << "请为以下小说情节块生成一段 80~150 字的客观剧情简述，保留关键事件、人物状态变化、伏笔与地点转移，用于传递给后续章节作为上下文：\n\n"
        << "【块标题】" << block.title << "\n"
        << "【正文】\n" << block.effective_content() << "\n";
    return oss.str();
}

std::string ContextCompiler::build_chat_context(
    const NovelProject& project,
    const std::string& selected_block_id,
    int max_tokens) {
    const bool enforce = (max_tokens > 0);
    std::ostringstream hdr;
    hdr << "【工程概览】《" << project.title << "》";
    if (!project.author.empty()) hdr << " | 作者：" << project.author;
    hdr << " | 共 " << project.blocks.size() << " 块 / "
        << project.characters.size() << " 人物 / "
        << project.locations.size() << " 地点 / "
        << project.settings.size() << " 物件与设定\n";
    if (!project.global_style_prompt.empty()) {
        hdr << "【全局写作要求与铁律】" << project.global_style_prompt << "\n";
    }
    std::string open_fs = format_open_foreshadowings_section(project);
    if (!open_fs.empty()) hdr << open_fs;

    const StoryBlock* sel_blk = nullptr;
    if (!selected_block_id.empty()) {
        auto sit = project.blocks.find(selected_block_id);
        if (sit != project.blocks.end()) {
            sel_blk = &sit->second;
            std::string badge = sel_blk->authoring_badge();
            std::string btag = (badge == "hybrid") ? "混写" : (badge == "human" ? "人工" : (badge == "ai" ? "AI" : ""));
            hdr << "\n【当前选中块】[" << sel_blk->id << "] " << sel_blk->title
                << " (parent=" << (sel_blk->parent_id.empty() ? "root" : sel_blk->parent_id)
                << ", 时间=" << (sel_blk->timeline_label.empty() ? "未填" : sel_blk->timeline_label)
                << ", 时间序=" << sel_blk->timeline_order;
            if (!btag.empty()) hdr << ", 创作状态=" << btag;
            hdr << ")\n";
            if (!sel_blk->prompt.empty()) hdr << "  Prompt: " << sel_blk->prompt << "\n";
            std::string s_sum = sel_blk->effective_summary();
            std::string s_con = sel_blk->effective_content();
            if (!StoryBlock::is_blank_text(s_sum)) hdr << "  简述: " << s_sum << "\n";
            if (!StoryBlock::is_blank_text(s_con)) {
                hdr << "  正文末尾片段: " << utf8_tail_chars(s_con, 300) << "\n";
            }
        }
    }

    std::string out = hdr.str();
    int total_budget = enforce ? max_tokens : 100000000;
    int rem = enforce ? std::max(0, total_budget - estimate_tokens(out)) : 100000000;
    if (enforce && rem <= 20) return out;

    // 统计与选中块 1~2 跳关联、同父子、同人物同地点的高优先级块
    std::set<std::string> priority_ids;
    std::set<std::string> sel_chars;
    std::string sel_loc;
    if (sel_blk) {
        priority_ids.insert(sel_blk->id);
        if (!sel_blk->parent_id.empty()) priority_ids.insert(sel_blk->parent_id);
        for (const auto& cid : sel_blk->children_ids) priority_ids.insert(cid);
        for (const auto& ch : sel_blk->character_ids) sel_chars.insert(ch);
        sel_loc = sel_blk->location_id;

        std::set<std::string> hop1;
        for (const auto& [eid, e] : project.edges) {
            if (e.domain != EdgeDomain::StoryLine) continue;
            if (e.source_id == sel_blk->id) hop1.insert(e.target_id);
            if (e.target_id == sel_blk->id) hop1.insert(e.source_id);
        }
        for (const auto& id1 : hop1) {
            priority_ids.insert(id1);
            for (const auto& [eid, e] : project.edges) {
                if (e.domain != EdgeDomain::StoryLine) continue;
                if (e.source_id == id1) priority_ids.insert(e.target_id);
                if (e.target_id == id1) priority_ids.insert(e.source_id);
            }
        }
        for (const auto& [id, blk] : project.blocks) {
            if (blk.parent_id == sel_blk->parent_id && !sel_blk->parent_id.empty()) {
                priority_ids.insert(id);
            }
            if (!sel_loc.empty() && blk.location_id == sel_loc) {
                priority_ids.insert(id);
            }
            for (const auto& ch : blk.character_ids) {
                if (sel_chars.count(ch)) {
                    priority_ids.insert(id);
                    break;
                }
            }
        }
    }

    std::vector<const StoryBlock*> sorted_blocks;
    sorted_blocks.reserve(project.blocks.size());
    for (const auto& [id, blk] : project.blocks) sorted_blocks.push_back(&blk);
    std::sort(sorted_blocks.begin(), sorted_blocks.end(), [](const StoryBlock* a, const StoryBlock* b) {
        if (a->timeline_order != b->timeline_order) return a->timeline_order < b->timeline_order;
        if (a->order_index != b->order_index) return a->order_index < b->order_index;
        return a->id < b->id;
    });

    auto format_compact_block = [&](const StoryBlock* b) {
        std::ostringstream bs;
        bs << "- [" << b->id << "] " << b->title
           << " | parent=" << (b->parent_id.empty() ? "root" : b->parent_id);
        if (!b->timeline_label.empty()) bs << " | 时间=" << b->timeline_label << "(#" << b->timeline_order << ")";
        if (!b->location_id.empty()) {
            auto lit = project.locations.find(b->location_id);
            bs << " | 地点=" << (lit != project.locations.end() ? lit->second.name : b->location_id);
        }
        if (!b->character_ids.empty()) {
            bs << " | 人物=";
            for (size_t i = 0; i < b->character_ids.size(); ++i) {
                if (i > 0) bs << ",";
                auto cit = project.characters.find(b->character_ids[i]);
                bs << (cit != project.characters.end() ? cit->second.name : b->character_ids[i]);
            }
        }
        bs << "\n";
        std::string bsum = b->effective_summary();
        if (!StoryBlock::is_blank_text(bsum)) {
            int actual = 0;
            std::string short_sum = utf8_head_chars(bsum, 80, &actual);
            if (short_sum.size() < bsum.size()) short_sum += "...";
            bs << "    简述: " << short_sum << "\n";
        }
        return bs.str();
    };

    // 按优先级依次挑入（先 Tier1，再按时间序的其余块），最终仍按时间线顺序渲染
    int block_budget = enforce ? std::max(120, (rem * 62) / 100) : 100000000;
    std::vector<std::string> block_lines(sorted_blocks.size());
    std::vector<int> block_tokens(sorted_blocks.size(), 0);
    for (size_t i = 0; i < sorted_blocks.size(); ++i) {
        block_lines[i] = format_compact_block(sorted_blocks[i]);
        block_tokens[i] = estimate_tokens(block_lines[i]);
    }

    std::vector<size_t> pick_order;
    pick_order.reserve(sorted_blocks.size());
    for (size_t i = 0; i < sorted_blocks.size(); ++i) {
        if (priority_ids.count(sorted_blocks[i]->id)) pick_order.push_back(i);
    }
    for (size_t i = 0; i < sorted_blocks.size(); ++i) {
        if (!priority_ids.count(sorted_blocks[i]->id)) pick_order.push_back(i);
    }

    std::vector<bool> keep_block(sorted_blocks.size(), false);
    std::set<std::string> kept_block_ids;
    int block_rem = enforce ? std::max(0, block_budget - 28) : 100000000;
    size_t omitted_blocks = 0;
    for (size_t idx : pick_order) {
        if (!enforce || block_tokens[idx] <= block_rem) {
            keep_block[idx] = true;
            kept_block_ids.insert(sorted_blocks[idx]->id);
            block_rem -= block_tokens[idx];
        } else {
            ++omitted_blocks;
        }
    }

    {
        std::ostringstream bs_hdr;
        bs_hdr << "\n【故事块摘要 (" << kept_block_ids.size() << "/" << sorted_blocks.size() << ")】\n";
        out += bs_hdr.str();
        for (size_t i = 0; i < sorted_blocks.size(); ++i) {
            if (keep_block[i]) out += block_lines[i];
        }
        if (omitted_blocks > 0) {
            out += "...（其余 " + std::to_string(omitted_blocks) +
                   " 个远端故事块已按上下文预算省略，可指定块 ID 展开）\n";
        }
    }

    rem = enforce ? std::max(0, total_budget - estimate_tokens(out)) : 100000000;
    auto try_append = [&](const std::string& piece) -> bool {
        if (piece.empty()) return true;
        if (enforce && estimate_tokens(out + piece) > total_budget) return false;
        out += piece;
        rem = enforce ? std::max(0, total_budget - estimate_tokens(out)) : 100000000;
        return true;
    };

    // 连线：优先包含两端都在 kept_block_ids 内的连线
    if (rem > 20) {
        std::vector<const GraphEdge*> story_edges;
        for (const auto& [eid, e] : project.edges) {
            if (e.domain == EdgeDomain::StoryLine) story_edges.push_back(&e);
        }
        std::sort(story_edges.begin(), story_edges.end(), [&](const GraphEdge* a, const GraphEdge* b) {
            int sa = (kept_block_ids.count(a->source_id) ? 1 : 0) + (kept_block_ids.count(a->target_id) ? 1 : 0);
            int sb = (kept_block_ids.count(b->source_id) ? 1 : 0) + (kept_block_ids.count(b->target_id) ? 1 : 0);
            if (sa != sb) return sa > sb;
            return a->id < b->id;
        });

        std::string edge_hdr = "\n【故事线连线】\n";
        if (!story_edges.empty() && try_append(edge_hdr)) {
            int edge_cap = enforce ? std::max(40, (rem * 45) / 100) : 100000000;
            int edge_used = 0;
            size_t dropped_edges = 0;
            for (const auto* e : story_edges) {
                std::ostringstream es;
                es << "- [" << e->id << "] " << e->source_id << " -> " << e->target_id
                   << " | 线名=" << (e->label.empty() ? "未命名" : e->label) << " | 色=" << e->color << "\n";
                std::string s = es.str();
                int st = estimate_tokens(s);
                if (enforce && edge_used + st > edge_cap) {
                    ++dropped_edges;
                    continue;
                }
                if (try_append(s)) edge_used += st;
                else ++dropped_edges;
            }
            if (dropped_edges > 0) {
                try_append("...（另有 " + std::to_string(dropped_edges) + " 条连线已省略）\n");
            }
        }
    }

    // 人物与关系
    if (rem > 20 && try_append("\n【人物与关系】\n")) {
        bool compact_prof = project.characters.size() > 12;
        for (const auto& [cid, c] : project.characters) {
            std::string prof = compact_prof ? utf8_head_chars(c.profile, 90) : c.profile;
            if (prof.size() < c.profile.size()) prof += "...";
            std::string line = "- [" + cid + "] " + c.name + "（" + c.role + "）：" + prof + "\n";
            if (!try_append(line)) break;
        }
        for (const auto& [eid, e] : project.edges) {
            if (e.domain != EdgeDomain::CharacterRel) continue;
            std::string line = "  * [" + eid + "] " + e.source_id + (e.directed ? " -> " : " <-> ") +
                               e.target_id + " [" + e.label + "]\n";
            if (!try_append(line)) break;
        }
    }

    // 地点版图
    if (rem > 20 && try_append("\n【地点版图】\n")) {
        bool compact_loc = project.locations.size() > 12;
        for (const auto& [lid, loc] : project.locations) {
            std::string desc = compact_loc ? utf8_head_chars(loc.description, 90) : loc.description;
            if (desc.size() < loc.description.size()) desc += "...";
            std::ostringstream ls;
            ls << "- [" << lid << "] " << loc.name << " (" << loc.map_coord.x << ", " << loc.map_coord.y << ")："
               << desc << "\n";
            if (!try_append(ls.str())) break;
        }
        for (const auto& [eid, e] : project.edges) {
            if (e.domain != EdgeDomain::LocationRoute) continue;
            std::string line = "  * [" + eid + "] " + e.source_id + " <-> " + e.target_id +
                               " [" + e.label + "]\n";
            if (!try_append(line)) break;
        }
    }

    // 物件设定及其他设定
    if (!project.settings.empty() && rem > 20 && try_append("\n【物件与其他设定】\n")) {
        bool compact_set = project.settings.size() > 12;
        for (const auto& [sid, st] : project.settings) {
            bool is_item = (LoreSetting::normalize_kind(st.kind) == "item");
            std::string func = compact_set ? utf8_head_chars(st.function_summary, 70) : st.function_summary;
            if (func.size() < st.function_summary.size()) func += "...";
            std::string desc = compact_set ? utf8_head_chars(st.description, 80) : st.description;
            if (desc.size() < st.description.size()) desc += "...";
            std::string holders = format_holder_names(project, st);
            std::ostringstream ss;
            ss << "- [" << sid << "][" << (is_item ? "物件" : "设定");
            if (!st.category.empty()) ss << "·" << st.category;
            ss << "] " << st.name;
            if (!holders.empty()) ss << " | " << (is_item ? "持有者=" : "关联人物=") << holders;
            if (!func.empty()) ss << " | 功能=" << func;
            if (!desc.empty()) ss << " | 设定=" << desc;
            ss << "\n";
            if (!try_append(ss.str())) break;
        }
    }

    return out;
}

std::vector<TraceHit> ContextCompiler::trace_by_character(const NovelProject& project, const std::string& character_id) {
    std::vector<TraceHit> hits;
    for (const auto& [id, blk] : project.blocks) {
        if (std::find(blk.character_ids.begin(), blk.character_ids.end(), character_id) != blk.character_ids.end()) {
            hits.push_back({blk.id, blk.title, blk.timeline_label, blk.timeline_order, blk.effective_summary()});
        }
    }
    std::sort(hits.begin(), hits.end(), [](const TraceHit& a, const TraceHit& b) {
        if (a.timeline_order != b.timeline_order) return a.timeline_order < b.timeline_order;
        return a.block_id < b.block_id;
    });
    return hits;
}

std::vector<TraceHit> ContextCompiler::trace_by_location(const NovelProject& project, const std::string& location_id) {
    std::vector<TraceHit> hits;
    for (const auto& [id, blk] : project.blocks) {
        if (blk.location_id == location_id) {
            hits.push_back({blk.id, blk.title, blk.timeline_label, blk.timeline_order, blk.effective_summary()});
        }
    }
    std::sort(hits.begin(), hits.end(), [](const TraceHit& a, const TraceHit& b) {
        if (a.timeline_order != b.timeline_order) return a.timeline_order < b.timeline_order;
        return a.block_id < b.block_id;
    });
    return hits;
}

std::vector<TraceHit> ContextCompiler::trace_by_setting(const NovelProject& project, const std::string& setting_id) {
    std::vector<TraceHit> hits;
    for (const auto& [id, blk] : project.blocks) {
        if (std::find(blk.setting_ids.begin(), blk.setting_ids.end(), setting_id) != blk.setting_ids.end()) {
            hits.push_back({blk.id, blk.title, blk.timeline_label, blk.timeline_order, blk.effective_summary()});
        }
    }
    std::sort(hits.begin(), hits.end(), [](const TraceHit& a, const TraceHit& b) {
        if (a.timeline_order != b.timeline_order) return a.timeline_order < b.timeline_order;
        return a.block_id < b.block_id;
    });
    return hits;
}

std::vector<TraceHit> ContextCompiler::trace_by_timeline(const NovelProject& project, int min_order, int max_order) {
    std::vector<TraceHit> hits;
    for (const auto& [id, blk] : project.blocks) {
        if (blk.timeline_order >= min_order && blk.timeline_order <= max_order) {
            hits.push_back({blk.id, blk.title, blk.timeline_label, blk.timeline_order, blk.effective_summary()});
        }
    }
    std::sort(hits.begin(), hits.end(), [](const TraceHit& a, const TraceHit& b) {
        if (a.timeline_order != b.timeline_order) return a.timeline_order < b.timeline_order;
        return a.block_id < b.block_id;
    });
    return hits;
}

CompiledContext ContextCompiler::compile_for_review(
    const NovelProject& project,
    const std::string& block_id,
    const CompileOptions& opts) {
    CompiledContext base = compile_for_block(project, block_id, opts);
    auto it = project.blocks.find(block_id);
    if (it == project.blocks.end()) return base;
    const StoryBlock& target = it->second;

    std::ostringstream sys;
    sys << "你是严谨的长篇小说【只读连续性审稿编辑】，正在审校《" << project.title << "》。\n";
    if (!project.global_style_prompt.empty()) {
        sys << "【全局写作要求与铁律】\n" << project.global_style_prompt << "\n";
    }
    sys << "【审稿原则】你只负责挑刺、核查一致性并提出修改建议，绝不直接替作者重写整章。请严格对照下方设定与前文，按以下 4 项输出简明审稿报告（每项若无问题直接写“无明显问题”）：\n"
        << "1. 人物 OOC 与动机核查：核对出场/提及人物的性格、口吻、核心秘密与关系链是否矛盾。\n"
        << "2. 物件持有者 / 地点 / 时间线穿帮：核对物件归属、功能限制、空间位置与前文简述是否冲突。\n"
        << "3. 伏笔账本与剧透红线：检查是否与未回收伏笔冲突、是否有自然呼应机会、是否越界提前剧透后续子场景。\n"
        << "4. 节奏与文风建议：给出 2~3 条具体可执行的改稿建议。\n";
    base.system_prompt = sys.str();

    std::ostringstream dyn;
    dyn << "【待审稿故事块】" << target.title;
    if (!target.timeline_label.empty()) dyn << " | 时间：" << target.timeline_label;
    dyn << "\n";
    if (!StoryBlock::is_blank_text(target.prompt)) {
        dyn << "【作者原定创作指令】\n" << target.prompt << "\n\n";
    }
    std::string boundary_sec = format_subsequent_siblings_boundary(project, target);
    if (!boundary_sec.empty()) {
        dyn << boundary_sec << "\n";
    }
    dyn << "【待审稿正文】\n" << target.effective_content() << "\n";
    base.dynamic_user_prompt = dyn.str();
    base.user_prompt = base.cacheable_context.empty()
        ? base.dynamic_user_prompt
        : (base.cacheable_context + "\n" + base.dynamic_user_prompt);
    base.estimated_tokens = estimate_tokens(base.system_prompt) + estimate_tokens(base.user_prompt);
    return base;
}

} // namespace storygraph
