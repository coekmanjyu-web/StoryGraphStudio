#include "app_backend.hpp"

#include "storygraph/exporter.hpp"
#include "storygraph/git_manager.hpp"
#include "storygraph/utf8_path.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <set>
#include <vector>

namespace storygraph::win32 {
namespace {

constexpr size_t kMaxUndoSteps = 60;

std::string ascii_lower(std::string s) {
    for (char& c : s) {
        unsigned char uc = static_cast<unsigned char>(c);
        if (uc < 0x80) {
            c = static_cast<char>(std::tolower(uc));
        }
    }
    return s;
}

std::string make_utf8_snippet(const std::string& text, size_t match_byte_pos, size_t query_byte_len) {
    if (text.empty()) return "";
    size_t start = match_byte_pos;
    int back = 0;
    while (start > 0 && back < 26) {
        --start;
        if ((static_cast<unsigned char>(text[start]) & 0xC0) != 0x80) {
            ++back;
        }
    }
    while (start < text.size() && (static_cast<unsigned char>(text[start]) & 0xC0) == 0x80) {
        ++start;
    }

    size_t end = std::min(text.size(), match_byte_pos + query_byte_len);
    int fwd = 0;
    while (end < text.size() && fwd < 52) {
        ++end;
        if (end < text.size() && (static_cast<unsigned char>(text[end]) & 0xC0) != 0x80) {
            ++fwd;
        }
    }
    while (end < text.size() && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) {
        ++end;
    }

    std::string raw = text.substr(start, end - start);
    std::string clean;
    clean.reserve(raw.size() + 8);
    if (start > 0) clean += "...";
    bool prev_space = false;
    for (char c : raw) {
        if (c == '\r' || c == '\n' || c == '\t') {
            if (!prev_space) clean.push_back(' ');
            prev_space = true;
        } else {
            clean.push_back(c);
            prev_space = (c == ' ');
        }
    }
    if (end < text.size()) clean += "...";
    return clean;
}

} // namespace

void AppBackend::clear_undo_history() {
    undo_stack_.clear();
    redo_stack_.clear();
}

void AppBackend::reconcile_ui_selection() {
    if (!current_parent_id_.empty() && !project_.blocks.count(current_parent_id_)) {
        current_parent_id_.clear();
    }
    if (!selected_block_id_.empty() && !project_.blocks.count(selected_block_id_)) {
        auto roots = project_.root_block_ids();
        selected_block_id_ = roots.empty() ? "" : roots.front();
    }
}

void AppBackend::push_undo_snapshot(const std::string& label, const std::string& coalesce_key) {
    const auto now = std::chrono::steady_clock::now();
    redo_stack_.clear();
    if (!coalesce_key.empty() && !undo_stack_.empty()) {
        auto& top = undo_stack_.back();
        if (top.kind == UndoSnapshot::Kind::FullProject &&
            top.coalesce_key == coalesce_key &&
            (now - top.timestamp) <= std::chrono::milliseconds(2200)) {
            top.timestamp = now;
            return;
        }
    }
    UndoSnapshot snap;
    snap.kind = UndoSnapshot::Kind::FullProject;
    snap.project = project_;
    snap.selected_block_id = selected_block_id_;
    snap.current_parent_id = current_parent_id_;
    snap.label = label;
    snap.timestamp = now;
    snap.coalesce_key = coalesce_key;
    undo_stack_.push_back(std::move(snap));
    if (undo_stack_.size() > kMaxUndoSteps) {
        undo_stack_.erase(undo_stack_.begin());
    }
}

void AppBackend::push_block_undo_snapshot(
    const std::string& block_id,
    const storygraph::StoryBlock& prev_block,
    const std::string& label,
    const std::string& coalesce_key) {
    const auto now = std::chrono::steady_clock::now();
    redo_stack_.clear();
    if (!coalesce_key.empty() && !undo_stack_.empty()) {
        auto& top = undo_stack_.back();
        if (top.kind == UndoSnapshot::Kind::SingleBlock &&
            top.entity_id == block_id &&
            top.coalesce_key == coalesce_key &&
            (now - top.timestamp) <= std::chrono::milliseconds(2200)) {
            top.timestamp = now;
            return;
        }
    }
    UndoSnapshot snap;
    snap.kind = UndoSnapshot::Kind::SingleBlock;
    snap.entity_id = block_id;
    snap.entity_existed = true;
    snap.block_data = prev_block;
    snap.selected_block_id = selected_block_id_;
    snap.current_parent_id = current_parent_id_;
    snap.label = label;
    snap.timestamp = now;
    snap.coalesce_key = coalesce_key;
    undo_stack_.push_back(std::move(snap));
    if (undo_stack_.size() > kMaxUndoSteps) {
        undo_stack_.erase(undo_stack_.begin());
    }
}

void AppBackend::push_char_undo_snapshot(
    const std::string& char_id,
    const storygraph::Character& prev_char,
    const std::string& label,
    const std::string& coalesce_key) {
    const auto now = std::chrono::steady_clock::now();
    redo_stack_.clear();
    if (!coalesce_key.empty() && !undo_stack_.empty()) {
        auto& top = undo_stack_.back();
        if (top.kind == UndoSnapshot::Kind::SingleCharacter &&
            top.entity_id == char_id &&
            top.coalesce_key == coalesce_key &&
            (now - top.timestamp) <= std::chrono::milliseconds(2200)) {
            top.timestamp = now;
            return;
        }
    }
    UndoSnapshot snap;
    snap.kind = UndoSnapshot::Kind::SingleCharacter;
    snap.entity_id = char_id;
    snap.entity_existed = true;
    snap.char_data = prev_char;
    snap.selected_block_id = selected_block_id_;
    snap.current_parent_id = current_parent_id_;
    snap.label = label;
    snap.timestamp = now;
    snap.coalesce_key = coalesce_key;
    undo_stack_.push_back(std::move(snap));
    if (undo_stack_.size() > kMaxUndoSteps) {
        undo_stack_.erase(undo_stack_.begin());
    }
}

void AppBackend::push_loc_undo_snapshot(
    const std::string& loc_id,
    const storygraph::Location& prev_loc,
    const std::string& label,
    const std::string& coalesce_key) {
    const auto now = std::chrono::steady_clock::now();
    redo_stack_.clear();
    if (!coalesce_key.empty() && !undo_stack_.empty()) {
        auto& top = undo_stack_.back();
        if (top.kind == UndoSnapshot::Kind::SingleLocation &&
            top.entity_id == loc_id &&
            top.coalesce_key == coalesce_key &&
            (now - top.timestamp) <= std::chrono::milliseconds(2200)) {
            top.timestamp = now;
            return;
        }
    }
    UndoSnapshot snap;
    snap.kind = UndoSnapshot::Kind::SingleLocation;
    snap.entity_id = loc_id;
    snap.entity_existed = true;
    snap.loc_data = prev_loc;
    snap.selected_block_id = selected_block_id_;
    snap.current_parent_id = current_parent_id_;
    snap.label = label;
    snap.timestamp = now;
    snap.coalesce_key = coalesce_key;
    undo_stack_.push_back(std::move(snap));
    if (undo_stack_.size() > kMaxUndoSteps) {
        undo_stack_.erase(undo_stack_.begin());
    }
}

void AppBackend::push_edge_undo_snapshot(
    const std::string& edge_id,
    const storygraph::GraphEdge& prev_edge,
    const std::string& label,
    const std::string& coalesce_key) {
    const auto now = std::chrono::steady_clock::now();
    redo_stack_.clear();
    if (!coalesce_key.empty() && !undo_stack_.empty()) {
        auto& top = undo_stack_.back();
        if (top.kind == UndoSnapshot::Kind::SingleEdge &&
            top.entity_id == edge_id &&
            top.coalesce_key == coalesce_key &&
            (now - top.timestamp) <= std::chrono::milliseconds(2200)) {
            top.timestamp = now;
            return;
        }
    }
    UndoSnapshot snap;
    snap.kind = UndoSnapshot::Kind::SingleEdge;
    snap.entity_id = edge_id;
    snap.entity_existed = true;
    snap.edge_data = prev_edge;
    snap.selected_block_id = selected_block_id_;
    snap.current_parent_id = current_parent_id_;
    snap.label = label;
    snap.timestamp = now;
    snap.coalesce_key = coalesce_key;
    undo_stack_.push_back(std::move(snap));
    if (undo_stack_.size() > kMaxUndoSteps) {
        undo_stack_.erase(undo_stack_.begin());
    }
}

namespace {
UndoSnapshot apply_and_swap_undo_snapshot(
    storygraph::NovelProject& project,
    std::string& selected_block_id,
    std::string& current_parent_id,
    UndoSnapshot target) {
    UndoSnapshot opposite;
    opposite.kind = target.kind;
    opposite.entity_id = target.entity_id;
    opposite.selected_block_id = selected_block_id;
    opposite.current_parent_id = current_parent_id;
    opposite.label = target.label;
    opposite.timestamp = std::chrono::steady_clock::now();

    switch (target.kind) {
        case UndoSnapshot::Kind::SingleBlock: {
            auto it = project.blocks.find(target.entity_id);
            opposite.entity_existed = (it != project.blocks.end());
            if (opposite.entity_existed) opposite.block_data = std::move(it->second);
            if (target.entity_existed) project.blocks[target.entity_id] = std::move(target.block_data);
            else project.blocks.erase(target.entity_id);
            break;
        }
        case UndoSnapshot::Kind::SingleCharacter: {
            auto it = project.characters.find(target.entity_id);
            opposite.entity_existed = (it != project.characters.end());
            if (opposite.entity_existed) opposite.char_data = std::move(it->second);
            if (target.entity_existed) project.characters[target.entity_id] = std::move(target.char_data);
            else project.characters.erase(target.entity_id);
            break;
        }
        case UndoSnapshot::Kind::SingleLocation: {
            auto it = project.locations.find(target.entity_id);
            opposite.entity_existed = (it != project.locations.end());
            if (opposite.entity_existed) opposite.loc_data = std::move(it->second);
            if (target.entity_existed) project.locations[target.entity_id] = std::move(target.loc_data);
            else project.locations.erase(target.entity_id);
            break;
        }
        case UndoSnapshot::Kind::SingleEdge: {
            auto it = project.edges.find(target.entity_id);
            opposite.entity_existed = (it != project.edges.end());
            if (opposite.entity_existed) opposite.edge_data = std::move(it->second);
            if (target.entity_existed) project.edges[target.entity_id] = std::move(target.edge_data);
            else project.edges.erase(target.entity_id);
            break;
        }
        case UndoSnapshot::Kind::FullProject:
        default: {
            opposite.project = std::move(project);
            project = std::move(target.project);
            break;
        }
    }
    selected_block_id = std::move(target.selected_block_id);
    current_parent_id = std::move(target.current_parent_id);
    return opposite;
}
} // namespace

bool AppBackend::perform_undo() {
    if (undo_stack_.empty()) {
        push_toast("当前没有可撤销的操作", false);
        return false;
    }
    UndoSnapshot target = std::move(undo_stack_.back());
    undo_stack_.pop_back();
    const bool is_single_block = (target.kind == UndoSnapshot::Kind::SingleBlock && target.entity_existed);
    const std::string blk_id = target.entity_id;
    const std::string lbl = target.label;

    UndoSnapshot redo_snap = apply_and_swap_undo_snapshot(
        project_, selected_block_id_, current_parent_id_, std::move(target));
    redo_stack_.push_back(std::move(redo_snap));
    if (redo_stack_.size() > kMaxUndoSteps) {
        redo_stack_.erase(redo_stack_.begin());
    }

    pending_candidates_.clear();
    reconcile_ui_selection();
    sync_project_ai_config();
    set_dirty(true);
    if (is_single_block && project_.blocks.count(blk_id)) {
        push_block_patch(blk_id);
    } else {
        push_full_state();
    }
    push_toast("已撤销：" + lbl, false);
    return true;
}

bool AppBackend::perform_redo() {
    if (redo_stack_.empty()) {
        push_toast("当前没有可重做的操作", false);
        return false;
    }
    UndoSnapshot target = std::move(redo_stack_.back());
    redo_stack_.pop_back();
    const bool is_single_block = (target.kind == UndoSnapshot::Kind::SingleBlock && target.entity_existed);
    const std::string blk_id = target.entity_id;
    const std::string lbl = target.label;

    UndoSnapshot undo_snap = apply_and_swap_undo_snapshot(
        project_, selected_block_id_, current_parent_id_, std::move(target));
    undo_stack_.push_back(std::move(undo_snap));
    if (undo_stack_.size() > kMaxUndoSteps) {
        undo_stack_.erase(undo_stack_.begin());
    }

    pending_candidates_.clear();
    reconcile_ui_selection();
    sync_project_ai_config();
    set_dirty(true);
    if (is_single_block && project_.blocks.count(blk_id)) {
        push_block_patch(blk_id);
    } else {
        push_full_state();
    }
    push_toast("已重做：" + lbl, false);
    return true;
}

std::vector<SearchHit> AppBackend::search_project(const std::string& query, const std::string& scope) const {
    std::vector<SearchHit> hits;
    std::string q = trim_str(query);
    if (q.empty()) return hits;

    std::string q_low = ascii_lower(q);
    constexpr size_t kMaxHits = 120;

    auto try_field = [&](const std::string& kind,
                         const std::string& id,
                         const std::string& title,
                         const std::string& field,
                         const std::string& field_label,
                         const std::string& val,
                         const std::string& parent_id,
                         const std::string& timeline_label) {
        if (hits.size() >= kMaxHits || val.empty()) return;
        std::string v_low = ascii_lower(val);
        size_t pos = v_low.find(q_low);
        if (pos == std::string::npos) return;
        SearchHit h;
        h.kind = kind;
        h.id = id;
        h.title = title;
        h.field = field;
        h.field_label = field_label;
        h.snippet = make_utf8_snippet(val, pos, q.size());
        h.parent_id = parent_id;
        h.timeline_label = timeline_label;
        hits.push_back(std::move(h));
    };

    if (scope == "all" || scope == "blocks") {
        std::vector<const StoryBlock*> ordered;
        ordered.reserve(project_.blocks.size());
        for (const auto& [_, blk] : project_.blocks) ordered.push_back(&blk);
        std::sort(ordered.begin(), ordered.end(), [](const StoryBlock* a, const StoryBlock* b) {
            if (a->timeline_order != b->timeline_order) return a->timeline_order < b->timeline_order;
            if (a->order_index != b->order_index) return a->order_index < b->order_index;
            return a->id < b->id;
        });

        for (const auto* b : ordered) {
            if (hits.size() >= kMaxHits) break;
            try_field("block", b->id, b->title, "title", "标题", b->title, b->parent_id, b->timeline_label);
            try_field("block", b->id, b->title, "human_content", "人工正文", b->human_content, b->parent_id, b->timeline_label);
            try_field("block", b->id, b->title, "content", "AI 正文", b->content, b->parent_id, b->timeline_label);
            try_field("block", b->id, b->title, "human_summary", "人工总结", b->human_summary, b->parent_id, b->timeline_label);
            try_field("block", b->id, b->title, "summary", "AI 简述", b->summary, b->parent_id, b->timeline_label);
            try_field("block", b->id, b->title, "prompt", "Prompt", b->prompt, b->parent_id, b->timeline_label);
            try_field("block", b->id, b->title, "timeline_label", "时间标签", b->timeline_label, b->parent_id, b->timeline_label);
        }
    }

    if ((scope == "all" || scope == "characters") && hits.size() < kMaxHits) {
        for (const auto& [_, c] : project_.characters) {
            if (hits.size() >= kMaxHits) break;
            try_field("character", c.id, c.name, "name", "姓名", c.name, "", "");
            try_field("character", c.id, c.name, "role", "身份定位", c.role, "", "");
            try_field("character", c.id, c.name, "profile", "人物设定", c.profile, "", "");
        }
    }

    if ((scope == "all" || scope == "locations") && hits.size() < kMaxHits) {
        for (const auto& [_, loc] : project_.locations) {
            if (hits.size() >= kMaxHits) break;
            try_field("location", loc.id, loc.name, "name", "地名", loc.name, "", "");
            try_field("location", loc.id, loc.name, "description", "地理与势力描述", loc.description, "", "");
        }
    }

    if ((scope == "all" || scope == "settings") && hits.size() < kMaxHits) {
        for (const auto& [_, st] : project_.settings) {
            if (hits.size() >= kMaxHits) break;
            std::string skind = LoreSetting::normalize_kind(st.kind);
            bool is_item = (skind == "item");
            bool is_fs = (skind == "foreshadow");
            try_field("setting", st.id, st.name, "name", is_fs ? "伏笔名" : (is_item ? "物件名" : "设定名"), st.name, "", st.category);
            try_field("setting", st.id, st.name, "category", "分类", st.category, "", st.category);
            try_field("setting", st.id, st.name, "function_summary", "核心功能/规则", st.function_summary, "", st.category);
            try_field("setting", st.id, st.name, "holder_notes", is_item ? "持有者说明" : "关联说明", st.holder_notes, "", st.category);
            try_field("setting", st.id, st.name, "description", "详细设定", st.description, "", st.category);
            if (!st.holder_ids.empty()) {
                std::string holder_names;
                for (const auto& hid : st.holder_ids) {
                    auto cit = project_.characters.find(hid);
                    if (cit != project_.characters.end()) {
                        if (!holder_names.empty()) holder_names += "、";
                        holder_names += cit->second.name;
                    }
                }
                try_field("setting", st.id, st.name, "holder_ids", is_item ? "持有者" : "关联人物", holder_names, "", st.category);
            }
        }
    }

    return hits;
}

std::string AppBackend::create_block_from_json(const JsonValue& payload) {
    StoryBlock blk;
    blk.id = next_id("blk");
    blk.parent_id = payload.at_or_null("parentId").as_string(
        payload.at_or_null("parent_id").as_string());
    if (!blk.parent_id.empty() && !project_.blocks.count(blk.parent_id)) {
        blk.parent_id.clear();
    }
    blk.title = payload.at_or_null("title").as_string("新建情节块");
    if (blk.title.empty()) blk.title = "新建情节块";
    blk.prompt = payload.at_or_null("prompt").as_string();
    blk.content = payload.at_or_null("content").as_string();
    blk.summary = payload.at_or_null("summary").as_string();
    blk.human_content = payload.at_or_null("humanContent").as_string(
        payload.at_or_null("human_content").as_string());
    blk.human_summary = payload.at_or_null("humanSummary").as_string(
        payload.at_or_null("human_summary").as_string());
    blk.content_mode = StoryBlock::normalize_hybrid_mode(
        payload.at_or_null("contentMode").as_string(
            payload.at_or_null("content_mode").as_string("human_first")));
    blk.summary_mode = StoryBlock::normalize_hybrid_mode(
        payload.at_or_null("summaryMode").as_string(
            payload.at_or_null("summary_mode").as_string("human_first")));
    blk.location_id = payload.at_or_null("locationId").as_string(
        payload.at_or_null("location_id").as_string());
    blk.timeline_label = payload.at_or_null("timelineLabel").as_string(
        payload.at_or_null("timeline_label").as_string());
    blk.timeline_order = payload.at_or_null("timelineOrder").as_int(
        payload.at_or_null("timeline_order").as_int(static_cast<int>(project_.blocks.size()) * 10 + 10));
    blk.accent_color = payload.at_or_null("accentColor").as_string(
        payload.at_or_null("accent_color").as_string("#6366F1"));

    int sibling_count = 0;
    for (const auto& [_, b] : project_.blocks) {
        if (b.parent_id == blk.parent_id) ++sibling_count;
    }
    double def_x = 120.0 + (sibling_count % 3) * 340.0;
    double def_y = 140.0 + (sibling_count / 3) * 240.0;
    blk.pos.x = payload.contains("x") ? payload.at_or_null("x").as_double(def_x) : def_x;
    blk.pos.y = payload.contains("y") ? payload.at_or_null("y").as_double(def_y) : def_y;
    blk.order_index = sibling_count + 1;

    const auto& cids = payload.contains("characterIds")
                           ? payload.at_or_null("characterIds")
                           : payload.at_or_null("character_ids");
    for (const auto& item : cids.as_array()) {
        std::string cid = item.as_string();
        if (!cid.empty()) blk.character_ids.push_back(cid);
    }
    const auto& sids = payload.contains("settingIds")
                           ? payload.at_or_null("settingIds")
                           : payload.at_or_null("setting_ids");
    for (const auto& item : sids.as_array()) {
        std::string sid = item.as_string();
        if (!sid.empty()) blk.setting_ids.push_back(sid);
    }

    project_.blocks[blk.id] = blk;
    if (!blk.parent_id.empty()) {
        auto& children = project_.blocks[blk.parent_id].children_ids;
        if (std::find(children.begin(), children.end(), blk.id) == children.end()) {
            children.push_back(blk.id);
        }
    }

    for (const auto& edge_spec : payload.at_or_null("initialEdges").as_array()) {
        std::string other_id = edge_spec.at_or_null("targetBlockId").as_string();
        if (other_id.empty() || !project_.blocks.count(other_id) || other_id == blk.id) continue;
        std::string dir = edge_spec.at_or_null("direction").as_string("from_other");
        GraphEdge e;
        e.id = next_id("edge");
        e.domain = EdgeDomain::StoryLine;
        if (dir == "from_new") {
            e.source_id = blk.id;
            e.target_id = other_id;
        } else {
            e.source_id = other_id;
            e.target_id = blk.id;
        }
        e.label = edge_spec.at_or_null("label").as_string("情节衔接");
        e.color = edge_spec.at_or_null("color").as_string("#38BDF8");
        e.directed = edge_spec.at_or_null("directed").as_bool(true);
        project_.edges[e.id] = std::move(e);
    }

    selected_block_id_ = blk.id;
    set_dirty(true);
    return blk.id;
}

bool AppBackend::update_block_from_json(const JsonValue& payload, bool* changed_out) {
    if (changed_out) *changed_out = false;
    std::string id = payload.at_or_null("id").as_string(
        payload.at_or_null("block_id").as_string());
    auto it = project_.blocks.find(id);
    if (it == project_.blocks.end()) return false;
    auto& blk = it->second;

    bool changed = false;
    auto set_str = [&](std::string& dst, const std::string& v) {
        if (dst != v) {
            dst = v;
            changed = true;
        }
    };
    auto set_int = [&](int& dst, int v) {
        if (dst != v) {
            dst = v;
            changed = true;
        }
    };

    if (payload.contains("title")) set_str(blk.title, payload.at_or_null("title").as_string(blk.title));
    if (payload.contains("prompt")) set_str(blk.prompt, payload.at_or_null("prompt").as_string());
    if (payload.contains("content")) set_str(blk.content, payload.at_or_null("content").as_string());
    if (payload.contains("summary")) set_str(blk.summary, payload.at_or_null("summary").as_string());
    if (payload.contains("humanContent")) set_str(blk.human_content, payload.at_or_null("humanContent").as_string());
    if (payload.contains("human_content")) set_str(blk.human_content, payload.at_or_null("human_content").as_string());
    if (payload.contains("humanSummary")) set_str(blk.human_summary, payload.at_or_null("humanSummary").as_string());
    if (payload.contains("human_summary")) set_str(blk.human_summary, payload.at_or_null("human_summary").as_string());
    if (payload.contains("contentMode")) set_str(blk.content_mode, StoryBlock::normalize_hybrid_mode(payload.at_or_null("contentMode").as_string("human_first")));
    if (payload.contains("content_mode")) set_str(blk.content_mode, StoryBlock::normalize_hybrid_mode(payload.at_or_null("content_mode").as_string("human_first")));
    if (payload.contains("summaryMode")) set_str(blk.summary_mode, StoryBlock::normalize_hybrid_mode(payload.at_or_null("summaryMode").as_string("human_first")));
    if (payload.contains("summary_mode")) set_str(blk.summary_mode, StoryBlock::normalize_hybrid_mode(payload.at_or_null("summary_mode").as_string("human_first")));
    if (payload.contains("locationId")) set_str(blk.location_id, payload.at_or_null("locationId").as_string());
    if (payload.contains("location_id")) set_str(blk.location_id, payload.at_or_null("location_id").as_string());
    if (payload.contains("timelineLabel")) set_str(blk.timeline_label, payload.at_or_null("timelineLabel").as_string());
    if (payload.contains("timeline_label")) set_str(blk.timeline_label, payload.at_or_null("timeline_label").as_string());
    if (payload.contains("timelineOrder")) set_int(blk.timeline_order, payload.at_or_null("timelineOrder").as_int(blk.timeline_order));
    if (payload.contains("timeline_order")) set_int(blk.timeline_order, payload.at_or_null("timeline_order").as_int(blk.timeline_order));
    if (payload.contains("accentColor")) set_str(blk.accent_color, payload.at_or_null("accentColor").as_string(blk.accent_color));
    if (payload.contains("accent_color")) set_str(blk.accent_color, payload.at_or_null("accent_color").as_string(blk.accent_color));
    if (payload.contains("orderIndex")) set_int(blk.order_index, payload.at_or_null("orderIndex").as_int(blk.order_index));

    if (payload.contains("characterIds") || payload.contains("character_ids")) {
        std::vector<std::string> next_chars;
        const auto& arr = payload.contains("characterIds")
                              ? payload.at_or_null("characterIds")
                              : payload.at_or_null("character_ids");
        for (const auto& v : arr.as_array()) {
            std::string cid = v.as_string();
            if (!cid.empty()) next_chars.push_back(cid);
        }
        if (blk.character_ids != next_chars) {
            blk.character_ids = std::move(next_chars);
            changed = true;
        }
    }
    if (payload.contains("settingIds") || payload.contains("setting_ids")) {
        std::vector<std::string> next_sets;
        const auto& arr = payload.contains("settingIds")
                              ? payload.at_or_null("settingIds")
                              : payload.at_or_null("setting_ids");
        for (const auto& v : arr.as_array()) {
            std::string sid = v.as_string();
            if (!sid.empty()) next_sets.push_back(sid);
        }
        if (blk.setting_ids != next_sets) {
            blk.setting_ids = std::move(next_sets);
            changed = true;
        }
    }

    if (changed) set_dirty(true);
    if (changed_out) *changed_out = changed;
    return true;
}

bool AppBackend::delete_block_recursive(const std::string& block_id) {
    auto it = project_.blocks.find(block_id);
    if (it == project_.blocks.end()) return false;

    std::string parent_id = it->second.parent_id;
    std::set<std::string> to_delete;
    std::vector<std::string> stack{block_id};
    while (!stack.empty()) {
        std::string cur = stack.back();
        stack.pop_back();
        if (!to_delete.insert(cur).second) continue;
        auto bit = project_.blocks.find(cur);
        if (bit == project_.blocks.end()) continue;
        for (const auto& cid : bit->second.children_ids) {
            stack.push_back(cid);
        }
        for (const auto& [bid, blk] : project_.blocks) {
            if (blk.parent_id == cur) stack.push_back(bid);
        }
    }

    if (!parent_id.empty() && project_.blocks.count(parent_id)) {
        auto& kids = project_.blocks[parent_id].children_ids;
        kids.erase(std::remove(kids.begin(), kids.end(), block_id), kids.end());
    }

    for (const auto& del_id : to_delete) {
        project_.blocks.erase(del_id);
        pending_candidates_.erase(del_id);
    }

    for (auto eit = project_.edges.begin(); eit != project_.edges.end();) {
        if (eit->second.domain == EdgeDomain::StoryLine &&
            (to_delete.count(eit->second.source_id) || to_delete.count(eit->second.target_id))) {
            eit = project_.edges.erase(eit);
        } else {
            ++eit;
        }
    }

    if (to_delete.count(selected_block_id_)) selected_block_id_.clear();
    if (to_delete.count(current_parent_id_)) current_parent_id_ = parent_id;
    set_dirty(true);
    return true;
}

std::string AppBackend::create_edge_from_json(const JsonValue& payload) {
    GraphEdge e;
    e.id = next_id("edge");
    e.domain = edge_domain_from_string(payload.at_or_null("domain").as_string("story_line"));
    e.source_id = payload.at_or_null("sourceId").as_string(payload.at_or_null("source_id").as_string());
    e.target_id = payload.at_or_null("targetId").as_string(payload.at_or_null("target_id").as_string());
    if (e.source_id.empty() || e.target_id.empty() || e.source_id == e.target_id) return "";

    e.label = payload.at_or_null("label").as_string();
    e.color = payload.at_or_null("color").as_string("#38BDF8");
    if (e.color.empty()) e.color = "#38BDF8";
    e.directed = payload.at_or_null("directed").as_bool(true);
    if (payload.contains("c1x")) e.ctrl1_offset.x = payload.at_or_null("c1x").as_double(80.0);
    if (payload.contains("c1y")) e.ctrl1_offset.y = payload.at_or_null("c1y").as_double(0.0);
    if (payload.contains("c2x")) e.ctrl2_offset.x = payload.at_or_null("c2x").as_double(-80.0);
    if (payload.contains("c2y")) e.ctrl2_offset.y = payload.at_or_null("c2y").as_double(0.0);

    project_.edges[e.id] = e;
    set_dirty(true);
    return e.id;
}

bool AppBackend::update_edge_from_json(const JsonValue& payload) {
    std::string id = payload.at_or_null("id").as_string();
    auto it = project_.edges.find(id);
    if (it == project_.edges.end()) return false;
    auto& e = it->second;
    if (payload.contains("label")) e.label = payload.at_or_null("label").as_string();
    if (payload.contains("color")) e.color = payload.at_or_null("color").as_string(e.color);
    if (payload.contains("directed")) e.directed = payload.at_or_null("directed").as_bool(e.directed);
    if (payload.contains("c1x")) e.ctrl1_offset.x = payload.at_or_null("c1x").as_double(e.ctrl1_offset.x);
    if (payload.contains("c1y")) e.ctrl1_offset.y = payload.at_or_null("c1y").as_double(e.ctrl1_offset.y);
    if (payload.contains("c2x")) e.ctrl2_offset.x = payload.at_or_null("c2x").as_double(e.ctrl2_offset.x);
    if (payload.contains("c2y")) e.ctrl2_offset.y = payload.at_or_null("c2y").as_double(e.ctrl2_offset.y);
    set_dirty(true);
    return true;
}

bool AppBackend::delete_edge_by_id(const std::string& edge_id) {
    if (project_.edges.erase(edge_id) == 0) return false;
    set_dirty(true);
    return true;
}

std::string AppBackend::create_character_from_json(const JsonValue& payload) {
    Character c;
    c.id = next_id("char");
    c.name = payload.at_or_null("name").as_string("新人物");
    if (c.name.empty()) c.name = "新人物";
    c.role = payload.at_or_null("role").as_string("配角");
    c.profile = payload.at_or_null("profile").as_string();
    c.accent_color = payload.at_or_null("accentColor").as_string(
        payload.at_or_null("accent_color").as_string("#10B981"));
    int cnt = static_cast<int>(project_.characters.size());
    c.pos.x = payload.contains("x") ? payload.at_or_null("x").as_double(140.0 + (cnt % 3) * 280.0)
                                    : (140.0 + (cnt % 3) * 280.0);
    c.pos.y = payload.contains("y") ? payload.at_or_null("y").as_double(140.0 + (cnt / 3) * 180.0)
                                    : (140.0 + (cnt / 3) * 180.0);
    project_.characters[c.id] = c;
    set_dirty(true);
    return c.id;
}

bool AppBackend::update_character_from_json(const JsonValue& payload) {
    std::string id = payload.at_or_null("id").as_string();
    auto it = project_.characters.find(id);
    if (it == project_.characters.end()) return false;
    auto& c = it->second;
    if (payload.contains("name")) c.name = payload.at_or_null("name").as_string(c.name);
    if (payload.contains("role")) c.role = payload.at_or_null("role").as_string();
    if (payload.contains("profile")) c.profile = payload.at_or_null("profile").as_string();
    if (payload.contains("accentColor")) c.accent_color = payload.at_or_null("accentColor").as_string(c.accent_color);
    if (payload.contains("x")) c.pos.x = payload.at_or_null("x").as_double(c.pos.x);
    if (payload.contains("y")) c.pos.y = payload.at_or_null("y").as_double(c.pos.y);
    set_dirty(true);
    return true;
}

bool AppBackend::delete_character_by_id(const std::string& char_id) {
    if (project_.characters.erase(char_id) == 0) return false;
    for (auto& [_, blk] : project_.blocks) {
        blk.character_ids.erase(
            std::remove(blk.character_ids.begin(), blk.character_ids.end(), char_id),
            blk.character_ids.end());
    }
    for (auto& [_, st] : project_.settings) {
        st.holder_ids.erase(
            std::remove(st.holder_ids.begin(), st.holder_ids.end(), char_id),
            st.holder_ids.end());
    }
    for (auto eit = project_.edges.begin(); eit != project_.edges.end();) {
        if (eit->second.domain == EdgeDomain::CharacterRel &&
            (eit->second.source_id == char_id || eit->second.target_id == char_id)) {
            eit = project_.edges.erase(eit);
        } else {
            ++eit;
        }
    }
    set_dirty(true);
    return true;
}

std::string AppBackend::create_location_from_json(const JsonValue& payload) {
    Location loc;
    loc.id = next_id("loc");
    loc.name = payload.at_or_null("name").as_string("新地点");
    if (loc.name.empty()) loc.name = "新地点";
    loc.parent_region_id = payload.at_or_null("parentRegionId").as_string();
    loc.description = payload.at_or_null("description").as_string();
    int cnt = static_cast<int>(project_.locations.size());
    double def_x = 180.0 + (cnt % 3) * 260.0;
    double def_y = 180.0 + (cnt / 3) * 220.0;
    loc.map_coord.x = payload.contains("mapX") ? payload.at_or_null("mapX").as_double(def_x)
                                               : payload.at_or_null("map_x").as_double(def_x);
    loc.map_coord.y = payload.contains("mapY") ? payload.at_or_null("mapY").as_double(def_y)
                                               : payload.at_or_null("map_y").as_double(def_y);
    loc.map_radius = payload.contains("radius") ? payload.at_or_null("radius").as_double(70.0) : 70.0;
    if (loc.map_radius < 20.0) loc.map_radius = 20.0;
    loc.region_color = payload.at_or_null("regionColor").as_string("#F59E0B");
    project_.locations[loc.id] = loc;
    set_dirty(true);
    return loc.id;
}

bool AppBackend::update_location_from_json(const JsonValue& payload) {
    std::string id = payload.at_or_null("id").as_string();
    auto it = project_.locations.find(id);
    if (it == project_.locations.end()) return false;
    auto& loc = it->second;
    if (payload.contains("name")) loc.name = payload.at_or_null("name").as_string(loc.name);
    if (payload.contains("parentRegionId")) loc.parent_region_id = payload.at_or_null("parentRegionId").as_string();
    if (payload.contains("description")) loc.description = payload.at_or_null("description").as_string();
    if (payload.contains("mapX")) loc.map_coord.x = payload.at_or_null("mapX").as_double(loc.map_coord.x);
    if (payload.contains("mapY")) loc.map_coord.y = payload.at_or_null("mapY").as_double(loc.map_coord.y);
    if (payload.contains("radius")) {
        double r = payload.at_or_null("radius").as_double(loc.map_radius);
        if (r >= 20.0) loc.map_radius = r;
    }
    if (payload.contains("regionColor")) loc.region_color = payload.at_or_null("regionColor").as_string(loc.region_color);
    set_dirty(true);
    return true;
}

bool AppBackend::delete_location_by_id(const std::string& loc_id) {
    if (project_.locations.erase(loc_id) == 0) return false;
    for (auto& [_, blk] : project_.blocks) {
        if (blk.location_id == loc_id) blk.location_id.clear();
    }
    for (auto& [_, st] : project_.settings) {
        if (st.location_id == loc_id) st.location_id.clear();
    }
    for (auto eit = project_.edges.begin(); eit != project_.edges.end();) {
        if (eit->second.domain == EdgeDomain::LocationRoute &&
            (eit->second.source_id == loc_id || eit->second.target_id == loc_id)) {
            eit = project_.edges.erase(eit);
        } else {
            ++eit;
        }
    }
    set_dirty(true);
    return true;
}

std::string AppBackend::create_setting_from_json(const JsonValue& payload) {
    LoreSetting st;
    st.id = next_id("set");
    st.kind = LoreSetting::normalize_kind(payload.at_or_null("kind").as_string("item"));
    st.status = LoreSetting::normalize_status(payload.at_or_null("status").as_string("open"));
    bool is_item = (st.kind == "item");
    bool is_fs = (st.kind == "foreshadow");
    std::string def_name = is_fs ? "新伏笔条目" : (is_item ? "新物件设定" : "新世界观设定");
    std::string def_cat = is_fs ? "核心伏笔" : (is_item ? "关键道具" : "世界规则");
    st.name = payload.at_or_null("name").as_string(def_name);
    if (st.name.empty()) st.name = def_name;
    st.category = payload.at_or_null("category").as_string(def_cat);
    st.function_summary = payload.at_or_null("functionSummary").as_string(
        payload.at_or_null("function_summary").as_string());
    st.holder_notes = payload.at_or_null("holderNotes").as_string(
        payload.at_or_null("holder_notes").as_string());
    st.location_id = payload.at_or_null("locationId").as_string(
        payload.at_or_null("location_id").as_string());
    st.description = payload.at_or_null("description").as_string();
    st.accent_color = payload.at_or_null("accentColor").as_string(
        payload.at_or_null("accent_color").as_string(is_item ? "#14B8A6" : "#A78BFA"));
    if (st.accent_color.empty()) st.accent_color = is_item ? "#14B8A6" : "#A78BFA";
    st.order_index = payload.contains("orderIndex")
                         ? payload.at_or_null("orderIndex").as_int(static_cast<int>(project_.settings.size()) + 1)
                         : static_cast<int>(project_.settings.size()) + 1;

    const auto& hids = payload.contains("holderIds")
                           ? payload.at_or_null("holderIds")
                           : payload.at_or_null("holder_ids");
    for (const auto& v : hids.as_array()) {
        std::string hid = v.as_string();
        if (!hid.empty()) st.holder_ids.push_back(hid);
    }

    project_.settings[st.id] = st;
    set_dirty(true);
    return st.id;
}

bool AppBackend::update_setting_from_json(const JsonValue& payload, bool* changed_out) {
    if (changed_out) *changed_out = false;
    std::string id = payload.at_or_null("id").as_string(
        payload.at_or_null("setting_id").as_string());
    auto it = project_.settings.find(id);
    if (it == project_.settings.end()) return false;
    auto& st = it->second;

    bool changed = false;
    auto set_str = [&](std::string& dst, const std::string& v) {
        if (dst != v) {
            dst = v;
            changed = true;
        }
    };
    auto set_int = [&](int& dst, int v) {
        if (dst != v) {
            dst = v;
            changed = true;
        }
    };

    if (payload.contains("kind")) set_str(st.kind, LoreSetting::normalize_kind(payload.at_or_null("kind").as_string(st.kind)));
    if (payload.contains("status")) set_str(st.status, LoreSetting::normalize_status(payload.at_or_null("status").as_string(st.status)));
    if (payload.contains("name")) set_str(st.name, payload.at_or_null("name").as_string(st.name));
    if (payload.contains("category")) set_str(st.category, payload.at_or_null("category").as_string());
    if (payload.contains("functionSummary")) set_str(st.function_summary, payload.at_or_null("functionSummary").as_string());
    if (payload.contains("function_summary")) set_str(st.function_summary, payload.at_or_null("function_summary").as_string());
    if (payload.contains("holderNotes")) set_str(st.holder_notes, payload.at_or_null("holderNotes").as_string());
    if (payload.contains("holder_notes")) set_str(st.holder_notes, payload.at_or_null("holder_notes").as_string());
    if (payload.contains("locationId")) set_str(st.location_id, payload.at_or_null("locationId").as_string());
    if (payload.contains("location_id")) set_str(st.location_id, payload.at_or_null("location_id").as_string());
    if (payload.contains("description")) set_str(st.description, payload.at_or_null("description").as_string());
    if (payload.contains("accentColor")) set_str(st.accent_color, payload.at_or_null("accentColor").as_string(st.accent_color));
    if (payload.contains("accent_color")) set_str(st.accent_color, payload.at_or_null("accent_color").as_string(st.accent_color));
    if (payload.contains("orderIndex")) set_int(st.order_index, payload.at_or_null("orderIndex").as_int(st.order_index));

    if (payload.contains("holderIds") || payload.contains("holder_ids")) {
        std::vector<std::string> next_holders;
        const auto& arr = payload.contains("holderIds")
                              ? payload.at_or_null("holderIds")
                              : payload.at_or_null("holder_ids");
        for (const auto& v : arr.as_array()) {
            std::string hid = v.as_string();
            if (!hid.empty()) next_holders.push_back(hid);
        }
        if (st.holder_ids != next_holders) {
            st.holder_ids = std::move(next_holders);
            changed = true;
        }
    }

    if (changed) set_dirty(true);
    if (changed_out) *changed_out = changed;
    return true;
}

bool AppBackend::delete_setting_by_id(const std::string& setting_id) {
    if (project_.settings.erase(setting_id) == 0) return false;
    for (auto& [_, blk] : project_.blocks) {
        blk.setting_ids.erase(
            std::remove(blk.setting_ids.begin(), blk.setting_ids.end(), setting_id),
            blk.setting_ids.end());
    }
    set_dirty(true);
    return true;
}

bool AppBackend::handle_hybrid_transfer(const std::string& block_id, const std::string& action) {
    auto it = project_.blocks.find(block_id);
    if (it == project_.blocks.end()) {
        push_toast("未找到目标故事块", true);
        return false;
    }

    std::string toast_msg;
    auto apply_op = [&](StoryBlock& blk) -> bool {
        auto append_with_sep = [](std::string& dst, const std::string& src, const char* sep) {
            if (StoryBlock::is_blank_text(dst)) {
                dst = src;
            } else {
                if (dst.back() != '\n') dst += sep;
                dst += src;
            }
        };
        if (action == "ai_to_human_replace") {
            if (StoryBlock::is_blank_text(blk.content)) {
                push_toast("当前 AI 正文区为空，无可采纳内容", true);
                return false;
            }
            blk.human_content = blk.content;
            toast_msg = "已将 AI 正文采纳至人工撰写区（可用 Ctrl+Z 撤销）";
        } else if (action == "ai_to_human_append") {
            if (StoryBlock::is_blank_text(blk.content)) {
                push_toast("当前 AI 正文区为空，无可追加内容", true);
                return false;
            }
            append_with_sep(blk.human_content, blk.content, "\n\n");
            toast_msg = "已将 AI 正文追加至人工撰写区末尾（可用 Ctrl+Z 撤销）";
        } else if (action == "human_to_ai_replace") {
            if (StoryBlock::is_blank_text(blk.human_content)) {
                push_toast("当前人工撰写区为空，无可同步内容", true);
                return false;
            }
            blk.content = blk.human_content;
            toast_msg = "已将人工正文同步到 AI 正文区";
        } else if (action == "ai_sum_to_human_replace") {
            if (StoryBlock::is_blank_text(blk.summary)) {
                push_toast("当前 AI 自动简述为空，无可复制内容", true);
                return false;
            }
            blk.human_summary = blk.summary;
            toast_msg = "已复制 AI 简述到人工总结区";
        } else if (action == "ai_sum_to_human_append") {
            if (StoryBlock::is_blank_text(blk.summary)) {
                push_toast("当前 AI 自动简述为空，无可追加内容", true);
                return false;
            }
            append_with_sep(blk.human_summary, blk.summary, "\n");
            toast_msg = "已将 AI 简述追加到人工总结区";
        } else if (action == "human_sum_to_ai_replace") {
            if (StoryBlock::is_blank_text(blk.human_summary)) {
                push_toast("当前人工总结区为空，无可同步内容", true);
                return false;
            }
            blk.summary = blk.human_summary;
            toast_msg = "已将人工总结同步到 AI 简述区";
        } else {
            push_toast("未知的双轨同步动作：" + action, true);
            return false;
        }
        return true;
    };

    StoryBlock probe = it->second;
    if (!apply_op(probe)) return false;

    push_undo_snapshot("双轨互导「" + it->second.title + "」");
    it->second = std::move(probe);
    set_dirty(true);
    push_full_state();
    push_toast(toast_msg, false);
    return true;
}

bool AppBackend::handle_graph_or_tool_message(const std::string& type, const JsonValue& msg) {
    if (type == "hybrid_transfer") {
        handle_hybrid_transfer(
            msg.at_or_null("blockId").as_string(),
            msg.at_or_null("action").as_string());
        return true;
    }
    if (type == "undo") {
        perform_undo();
        return true;
    }
    if (type == "redo") {
        perform_redo();
        return true;
    }
    if (type == "global_search") {
        std::string query = msg.at_or_null("query").as_string();
        std::string scope = msg.at_or_null("scope").as_string("all");
        auto hits = search_project(query, scope);
        JsonValue resp = JsonValue::object();
        resp["type"] = "search_results";
        resp["query"] = query;
        resp["scope"] = scope;
        resp["totalCount"] = static_cast<int>(hits.size());
        JsonValue arr = JsonValue::array();
        for (const auto& h : hits) {
            JsonValue item = JsonValue::object();
            item["kind"] = h.kind;
            item["id"] = h.id;
            item["title"] = h.title;
            item["field"] = h.field;
            item["fieldLabel"] = h.field_label;
            item["snippet"] = h.snippet;
            item["parentId"] = h.parent_id;
            item["timelineLabel"] = h.timeline_label;
            arr.push_back(std::move(item));
        }
        resp["hits"] = std::move(arr);
        post_json_obj(resp);
        return true;
    }
    if (type == "update_project_meta") {
        bool changed = false;
        std::string nt = msg.contains("title") ? msg.at_or_null("title").as_string(project_.title) : project_.title;
        std::string na = msg.contains("author") ? msg.at_or_null("author").as_string() : project_.author;
        std::string ng = msg.contains("globalStylePrompt") ? msg.at_or_null("globalStylePrompt").as_string() : project_.global_style_prompt;
        if (nt != project_.title || na != project_.author || ng != project_.global_style_prompt) {
            push_undo_snapshot("修改小说元信息");
            project_.title = std::move(nt);
            project_.author = std::move(na);
            project_.global_style_prompt = std::move(ng);
            set_dirty(true);
            changed = true;
        }
        if (changed) {
            update_host_window_title();
            push_full_state();
        }
        return true;
    }
    if (type == "create_block") {
        push_undo_snapshot("新建故事块");
        create_block_from_json(msg);
        push_full_state();
        push_toast("已创建新故事块", false);
        return true;
    }
    if (type == "update_block") {
        std::string id = msg.at_or_null("id").as_string(msg.at_or_null("block_id").as_string());
        auto it = project_.blocks.find(id);
        if (it == project_.blocks.end()) return true;
        std::string label = "编辑「" + it->second.title + "」";
        StoryBlock prev_blk = it->second;
        bool changed = false;
        if (update_block_from_json(msg, &changed) && changed) {
            bool silent = msg.at_or_null("silent").as_bool(false);
            push_block_undo_snapshot(id, prev_blk, label, silent ? ("edit:" + id) : "");
            if (silent) {
                push_dirty_flag();
            } else {
                push_block_patch(id);
            }
        }
        return true;
    }
    if (type == "move_block") {
        std::string id = msg.at_or_null("id").as_string();
        auto it = project_.blocks.find(id);
        if (it != project_.blocks.end()) {
            double nx = msg.at_or_null("x").as_double(it->second.pos.x);
            double ny = msg.at_or_null("y").as_double(it->second.pos.y);
            if (nx != it->second.pos.x || ny != it->second.pos.y) {
                push_block_undo_snapshot(id, it->second, "移动故事块「" + it->second.title + "」", "move_blk:" + id);
                it->second.pos.x = nx;
                it->second.pos.y = ny;
                set_dirty(true);
                push_dirty_flag();
            }
        }
        return true;
    }
    if (type == "delete_block") {
        std::string id = msg.at_or_null("id").as_string();
        if (project_.blocks.count(id)) {
            std::string title = project_.blocks.at(id).title;
            push_undo_snapshot("删除故事块「" + title + "」");
            if (delete_block_recursive(id)) {
                push_full_state();
                push_toast("已删除故事块及其子块（可 Ctrl+Z 撤销）", false);
            }
        }
        return true;
    }
    if (type == "create_edge") {
        push_undo_snapshot("新建连线");
        if (!create_edge_from_json(msg).empty()) {
            push_full_state();
        } else {
            undo_stack_.pop_back();
        }
        return true;
    }
    if (type == "update_edge") {
        std::string eid = msg.at_or_null("id").as_string();
        if (project_.edges.count(eid)) {
            bool silent = msg.at_or_null("silent").as_bool(false);
            push_edge_undo_snapshot(eid, project_.edges.at(eid), "修改连线", silent ? ("edge:" + eid) : "");
            if (update_edge_from_json(msg)) {
                if (silent) push_dirty_flag();
                else push_full_state();
            }
        }
        return true;
    }
    if (type == "delete_edge") {
        std::string eid = msg.at_or_null("id").as_string();
        if (project_.edges.count(eid)) {
            push_undo_snapshot("删除连线");
            if (delete_edge_by_id(eid)) push_full_state();
        }
        return true;
    }
    if (type == "create_character") {
        push_undo_snapshot("新建人物");
        create_character_from_json(msg);
        push_full_state();
        push_toast("已新建人物", false);
        return true;
    }
    if (type == "update_character") {
        std::string cid = msg.at_or_null("id").as_string();
        if (project_.characters.count(cid)) {
            push_undo_snapshot("编辑人物");
            if (update_character_from_json(msg)) push_full_state();
        }
        return true;
    }
    if (type == "move_character") {
        std::string id = msg.at_or_null("id").as_string();
        auto it = project_.characters.find(id);
        if (it != project_.characters.end()) {
            double nx = msg.at_or_null("x").as_double(it->second.pos.x);
            double ny = msg.at_or_null("y").as_double(it->second.pos.y);
            if (nx != it->second.pos.x || ny != it->second.pos.y) {
                push_char_undo_snapshot(id, it->second, "移动人物「" + it->second.name + "」", "move_char:" + id);
                it->second.pos.x = nx;
                it->second.pos.y = ny;
                set_dirty(true);
                push_dirty_flag();
            }
        }
        return true;
    }
    if (type == "delete_character") {
        std::string cid = msg.at_or_null("id").as_string();
        if (project_.characters.count(cid)) {
            push_undo_snapshot("删除人物");
            if (delete_character_by_id(cid)) {
                push_full_state();
                push_toast("已删除人物（可撤销）", false);
            }
        }
        return true;
    }
    if (type == "create_location") {
        push_undo_snapshot("新建地点");
        create_location_from_json(msg);
        push_full_state();
        push_toast("已新建地点", false);
        return true;
    }
    if (type == "update_location") {
        std::string lid = msg.at_or_null("id").as_string();
        if (project_.locations.count(lid)) {
            push_undo_snapshot("编辑地点");
            if (update_location_from_json(msg)) push_full_state();
        }
        return true;
    }
    if (type == "move_location") {
        std::string id = msg.at_or_null("id").as_string();
        auto it = project_.locations.find(id);
        if (it != project_.locations.end()) {
            double nx = msg.at_or_null("mapX").as_double(it->second.map_coord.x);
            double ny = msg.at_or_null("mapY").as_double(it->second.map_coord.y);
            if (nx != it->second.map_coord.x || ny != it->second.map_coord.y) {
                push_loc_undo_snapshot(id, it->second, "移动地点「" + it->second.name + "」", "move_loc:" + id);
                it->second.map_coord.x = nx;
                it->second.map_coord.y = ny;
                set_dirty(true);
                push_dirty_flag();
            }
        }
        return true;
    }
    if (type == "delete_location") {
        std::string lid = msg.at_or_null("id").as_string();
        if (project_.locations.count(lid)) {
            push_undo_snapshot("删除地点");
            if (delete_location_by_id(lid)) {
                push_full_state();
                push_toast("已删除地点（可撤销）", false);
            }
        }
        return true;
    }
    if (type == "create_setting") {
        std::string kind = LoreSetting::normalize_kind(msg.at_or_null("kind").as_string("item"));
        std::string kind_lbl = (kind == "foreshadow") ? "伏笔条目" : (kind == "item" ? "物件设定" : "其他设定");
        push_undo_snapshot("新建" + kind_lbl);
        std::string sid = create_setting_from_json(msg);
        push_full_state();
        JsonValue ack = JsonValue::object();
        ack["type"] = "setting_created";
        ack["id"] = sid;
        post_json_obj(ack);
        push_toast("已新建" + kind_lbl, false);
        return true;
    }
    if (type == "update_setting") {
        std::string sid = msg.at_or_null("id").as_string(msg.at_or_null("setting_id").as_string());
        std::string label = "编辑设定";
        if (project_.settings.count(sid)) label = "编辑「" + project_.settings.at(sid).name + "」";
        NovelProject prev = project_;
        bool changed = false;
        if (update_setting_from_json(msg, &changed) && changed) {
            NovelProject after = std::move(project_);
            project_ = std::move(prev);
            bool silent = msg.at_or_null("silent").as_bool(false);
            push_undo_snapshot(label, silent ? ("edit_set:" + sid) : "");
            project_ = std::move(after);
            sync_project_ai_config();
            if (silent) push_dirty_flag();
            else push_full_state();
        }
        return true;
    }
    if (type == "delete_setting") {
        std::string sid = msg.at_or_null("id").as_string();
        if (project_.settings.count(sid)) {
            std::string sname = project_.settings.at(sid).name;
            push_undo_snapshot("删除设定「" + sname + "」");
            if (delete_setting_by_id(sid)) {
                push_full_state();
                push_toast("已删除设定（可 Ctrl+Z 撤销）", false);
            }
        }
        return true;
    }
    if (type == "git_init") {
        if (workspace_dir_.empty()) {
            if (!save_workspace_interactive(owner_hwnd_)) return true;
        } else if (dirty_) {
            save_workspace_dir(workspace_dir_, true);
        }
        GitManager gm(path_from_utf8(workspace_dir_));
        std::string out;
        bool ok = gm.init_repo(&out);
        push_full_state();
        push_toast(ok ? "Git 仓库初始化成功" : out, !ok);
        return true;
    }
    if (type == "git_snapshot") {
        if (workspace_dir_.empty()) {
            if (!save_workspace_interactive(owner_hwnd_)) return true;
        } else if (dirty_) {
            if (!save_workspace_dir(workspace_dir_, true)) return true;
        }
        GitManager gm(path_from_utf8(workspace_dir_));
        std::string out;
        if (!gm.is_repo() && !gm.init_repo(&out)) {
            push_toast("Git 初始化失败：" + out, true);
            return true;
        }
        std::string commit_msg = trim_str(msg.at_or_null("message").as_string());
        if (commit_msg.empty()) commit_msg = "StoryGraph 剧情快照";
        bool ok = gm.snapshot(commit_msg, &out);
        push_full_state();
        push_toast(ok ? ("Git 快照已提交：" + commit_msg) : out, !ok);
        return true;
    }
    if (type == "git_create_branch") {
        if (workspace_dir_.empty()) {
            push_toast("请先绑定并保存工作区目录再操作 Git 分支", true);
            return true;
        }
        std::string bname = trim_str(msg.at_or_null("branchName").as_string());
        if (bname.empty()) {
            push_toast("请输入新分支名称", true);
            return true;
        }
        if (dirty_) save_workspace_dir(workspace_dir_, true);
        GitManager gm(path_from_utf8(workspace_dir_));
        std::string out;
        if (!gm.is_repo()) {
            push_toast("当前工作区尚未初始化 Git，请先执行一次 Git 快照", true);
            return true;
        }
        bool ok = gm.create_and_switch_branch(bname, &out);
        push_full_state();
        push_toast(ok ? ("已创建并切换至新分支：" + bname) : out, !ok);
        return true;
    }
    if (type == "git_switch_branch") {
        if (workspace_dir_.empty()) return true;
        std::string bname = trim_str(msg.at_or_null("branchName").as_string());
        if (bname.empty()) return true;
        if (!confirm_discard_or_save_if_dirty(
                owner_hwnd_,
                L"当前工程有未保存的修改。\n切换 Git 分支前是否先保存当前内容？")) {
            return true;
        }
        GitManager gm(path_from_utf8(workspace_dir_));
        std::string out;
        if (!gm.switch_branch(bname, &out)) {
            push_toast("切换分支失败：" + out, true);
            return true;
        }
        open_workspace_dir(workspace_dir_, false);
        push_full_state();
        push_toast("已切换至分支「" + bname + "」并重新载入剧情", false);
        return true;
    }
    if (type == "export_novel") {
        std::string fmt = msg.at_or_null("format").as_string("md_with_summary");
        std::string base_name = project_.title.empty() ? "exported_novel" : project_.title;
        bool is_txt = (fmt == "txt");
        std::wstring def_name = utf8_to_wide(base_name + (is_txt ? ".txt" : ".md"));
        std::string out_path = pick_save_file_dialog(
            owner_hwnd_,
            is_txt ? L"导出纯文本小说 (.txt)" : L"导出 Markdown 小说 (.md)",
            def_name,
            is_txt ? L"纯文本文档 (*.txt)" : L"Markdown 文档 (*.md)",
            is_txt ? L"*.txt" : L"*.md",
            is_txt ? L"txt" : L"md");
        if (out_path.empty()) return true;

        std::string err;
        bool ok = is_txt
                      ? Exporter::export_plain_text_file(project_, path_from_utf8(out_path), &err)
                      : Exporter::export_markdown_file(project_, path_from_utf8(out_path), fmt == "md_with_summary", &err);
        push_toast(ok ? ("已成功导出至：" + out_path) : ("导出失败：" + err), !ok);
        return true;
    }
    return false;
}

} // namespace storygraph::win32
