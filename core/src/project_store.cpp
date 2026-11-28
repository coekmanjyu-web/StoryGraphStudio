#include "storygraph/project_store.hpp"
#include "storygraph/json_lite.hpp"
#include "storygraph/utf8_path.hpp"

#include <fstream>
#include <sstream>

namespace storygraph {
namespace {

bool write_text(const std::filesystem::path& p, const std::string& content, std::string* err) {
    std::ofstream ofs(p, std::ios::binary);
    if (!ofs) {
        if (err) *err = "Failed to open file for writing: " + path_to_utf8(p);
        return false;
    }
    ofs << content;
    if (!ofs.good()) {
        if (err) *err = "Failed while writing file: " + path_to_utf8(p);
        return false;
    }
    return true;
}

bool read_text(const std::filesystem::path& p, std::string& out, std::string* err) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) {
        if (err) *err = "Failed to open file for reading: " + path_to_utf8(p);
        return false;
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    out = oss.str();
    return true;
}

template <typename MapT>
void cleanup_stale_json_files(const std::filesystem::path& subdir, const MapT& valid_map) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::exists(subdir, ec)) return;
    for (const auto& entry : fs::directory_iterator(subdir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        if (entry.path().extension() != ".json") continue;
        std::string stem = path_to_utf8(entry.path().stem());
        if (valid_map.find(stem) == valid_map.end()) {
            fs::remove(entry.path(), ec);
        }
    }
}

JsonValue vec2_to_json(const Vec2& v) {
    JsonValue obj = JsonValue::object();
    obj["x"] = v.x;
    obj["y"] = v.y;
    return obj;
}

Vec2 vec2_from_json(const JsonValue& j) {
    Vec2 v;
    v.x = j.at_or_null("x").as_double(0.0);
    v.y = j.at_or_null("y").as_double(0.0);
    return v;
}

JsonValue str_vec_to_json(const std::vector<std::string>& vec) {
    JsonValue arr = JsonValue::array();
    for (const auto& s : vec) arr.push_back(s);
    return arr;
}

std::vector<std::string> str_vec_from_json(const JsonValue& j) {
    std::vector<std::string> out;
    for (const auto& item : j.as_array()) out.push_back(item.as_string());
    return out;
}

JsonValue block_to_json(const StoryBlock& b) {
    JsonValue j = JsonValue::object();
    j["id"] = b.id;
    j["parent_id"] = b.parent_id;
    j["children_ids"] = str_vec_to_json(b.children_ids);
    j["title"] = b.title;
    j["prompt"] = b.prompt;
    j["content"] = b.content;
    j["summary"] = b.summary;
    j["human_content"] = b.human_content;
    j["human_summary"] = b.human_summary;
    if (!b.last_reasoning.empty()) j["last_reasoning"] = b.last_reasoning;
    j["content_mode"] = StoryBlock::normalize_hybrid_mode(b.content_mode);
    j["summary_mode"] = StoryBlock::normalize_hybrid_mode(b.summary_mode);
    j["character_ids"] = str_vec_to_json(b.character_ids);
    j["setting_ids"] = str_vec_to_json(b.setting_ids);
    j["location_id"] = b.location_id;
    j["timeline_label"] = b.timeline_label;
    j["timeline_order"] = b.timeline_order;
    j["pos"] = vec2_to_json(b.pos);
    j["size"] = vec2_to_json(b.size);
    j["accent_color"] = b.accent_color;
    j["order_index"] = b.order_index;
    return j;
}

StoryBlock block_from_json(const JsonValue& j) {
    StoryBlock b;
    b.id = j.at_or_null("id").as_string();
    b.parent_id = j.at_or_null("parent_id").as_string();
    b.children_ids = str_vec_from_json(j.at_or_null("children_ids"));
    b.title = j.at_or_null("title").as_string();
    b.prompt = j.at_or_null("prompt").as_string();
    b.content = j.at_or_null("content").as_string();
    b.summary = j.at_or_null("summary").as_string();
    b.human_content = j.at_or_null("human_content").as_string();
    b.human_summary = j.at_or_null("human_summary").as_string();
    b.last_reasoning = j.at_or_null("last_reasoning").as_string();
    b.content_mode = StoryBlock::normalize_hybrid_mode(j.at_or_null("content_mode").as_string("human_first"));
    b.summary_mode = StoryBlock::normalize_hybrid_mode(j.at_or_null("summary_mode").as_string("human_first"));
    b.character_ids = str_vec_from_json(j.at_or_null("character_ids"));
    b.setting_ids = str_vec_from_json(j.at_or_null("setting_ids"));
    b.location_id = j.at_or_null("location_id").as_string();
    b.timeline_label = j.at_or_null("timeline_label").as_string();
    b.timeline_order = j.at_or_null("timeline_order").as_int(0);
    b.pos = vec2_from_json(j.at_or_null("pos"));
    b.size = vec2_from_json(j.at_or_null("size"));
    b.accent_color = j.at_or_null("accent_color").as_string("#6366F1");
    b.order_index = j.at_or_null("order_index").as_int(0);
    return b;
}

JsonValue edge_to_json(const GraphEdge& e) {
    JsonValue j = JsonValue::object();
    j["id"] = e.id;
    j["domain"] = to_string(e.domain);
    j["source_id"] = e.source_id;
    j["target_id"] = e.target_id;
    j["label"] = e.label;
    j["color"] = e.color;
    j["directed"] = e.directed;
    j["ctrl1_offset"] = vec2_to_json(e.ctrl1_offset);
    j["ctrl2_offset"] = vec2_to_json(e.ctrl2_offset);
    return j;
}

GraphEdge edge_from_json(const JsonValue& j) {
    GraphEdge e;
    e.id = j.at_or_null("id").as_string();
    e.domain = edge_domain_from_string(j.at_or_null("domain").as_string("story_line"));
    e.source_id = j.at_or_null("source_id").as_string();
    e.target_id = j.at_or_null("target_id").as_string();
    e.label = j.at_or_null("label").as_string();
    e.color = j.at_or_null("color").as_string("#38BDF8");
    e.directed = j.at_or_null("directed").as_bool(true);
    e.ctrl1_offset = vec2_from_json(j.at_or_null("ctrl1_offset"));
    e.ctrl2_offset = vec2_from_json(j.at_or_null("ctrl2_offset"));
    return e;
}

JsonValue character_to_json(const Character& c) {
    JsonValue j = JsonValue::object();
    j["id"] = c.id;
    j["name"] = c.name;
    j["role"] = c.role;
    j["profile"] = c.profile;
    j["accent_color"] = c.accent_color;
    j["pos"] = vec2_to_json(c.pos);
    return j;
}

Character character_from_json(const JsonValue& j) {
    Character c;
    c.id = j.at_or_null("id").as_string();
    c.name = j.at_or_null("name").as_string();
    c.role = j.at_or_null("role").as_string();
    c.profile = j.at_or_null("profile").as_string();
    c.accent_color = j.at_or_null("accent_color").as_string("#10B981");
    c.pos = vec2_from_json(j.at_or_null("pos"));
    return c;
}

JsonValue location_to_json(const Location& loc) {
    JsonValue j = JsonValue::object();
    j["id"] = loc.id;
    j["name"] = loc.name;
    j["parent_region_id"] = loc.parent_region_id;
    j["description"] = loc.description;
    j["map_coord"] = vec2_to_json(loc.map_coord);
    j["map_radius"] = loc.map_radius;
    j["region_color"] = loc.region_color;
    return j;
}

Location location_from_json(const JsonValue& j) {
    Location loc;
    loc.id = j.at_or_null("id").as_string();
    loc.name = j.at_or_null("name").as_string();
    loc.parent_region_id = j.at_or_null("parent_region_id").as_string();
    loc.description = j.at_or_null("description").as_string();
    loc.map_coord = vec2_from_json(j.at_or_null("map_coord"));
    loc.map_radius = j.at_or_null("map_radius").as_double(60.0);
    loc.region_color = j.at_or_null("region_color").as_string("#F59E0B");
    return loc;
}

JsonValue setting_to_json(const LoreSetting& s) {
    JsonValue j = JsonValue::object();
    j["id"] = s.id;
    j["kind"] = LoreSetting::normalize_kind(s.kind);
    j["name"] = s.name;
    j["category"] = s.category;
    j["function_summary"] = s.function_summary;
    j["holder_ids"] = str_vec_to_json(s.holder_ids);
    j["holder_notes"] = s.holder_notes;
    j["location_id"] = s.location_id;
    j["description"] = s.description;
    j["accent_color"] = s.accent_color;
    j["order_index"] = s.order_index;
    return j;
}

LoreSetting setting_from_json(const JsonValue& j) {
    LoreSetting s;
    s.id = j.at_or_null("id").as_string();
    s.kind = LoreSetting::normalize_kind(j.at_or_null("kind").as_string("item"));
    s.name = j.at_or_null("name").as_string();
    s.category = j.at_or_null("category").as_string();
    s.function_summary = j.at_or_null("function_summary").as_string();
    s.holder_ids = str_vec_from_json(j.at_or_null("holder_ids"));
    s.holder_notes = j.at_or_null("holder_notes").as_string();
    s.location_id = j.at_or_null("location_id").as_string();
    s.description = j.at_or_null("description").as_string();
    s.accent_color = j.at_or_null("accent_color").as_string("#14B8A6");
    s.order_index = j.at_or_null("order_index").as_int(0);
    return s;
}

} // namespace

bool ProjectStore::save(const NovelProject& project, const std::filesystem::path& dir, std::string* error_out) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(dir / "blocks", ec);
    fs::create_directories(dir / "characters", ec);
    fs::create_directories(dir / "locations", ec);
    fs::create_directories(dir / "settings", ec);
    if (ec) {
        if (error_out) *error_out = "Failed to create project directories: " + ec.message();
        return false;
    }

    // 1. project.json（不把 api_key 写入 Git 追踪的主项目文件，避免误提交密钥）
    JsonValue meta = JsonValue::object();
    meta["project_id"] = project.project_id;
    meta["title"] = project.title;
    meta["author"] = project.author;
    meta["global_style_prompt"] = project.global_style_prompt;
    JsonValue ai = JsonValue::object();
    ai["provider"] = project.ai_config.provider;
    ai["base_url"] = project.ai_config.base_url;
    ai["model"] = project.ai_config.model;
    ai["thinking_level"] = project.ai_config.thinking_level;
    ai["temperature"] = project.ai_config.temperature;
    ai["max_context_tokens"] = project.ai_config.max_context_tokens;
    ai["upstream_tail_chars"] = project.ai_config.upstream_tail_chars;
    ai["max_chat_context_tokens"] = project.ai_config.max_chat_context_tokens;
    meta["ai_config"] = ai;
    if (!write_text(dir / "project.json", meta.dump(2) + "\n", error_out)) return false;

    // 2. graph.json（统一保存所有连线，diff 清晰）
    JsonValue graph = JsonValue::object();
    JsonValue edges_arr = JsonValue::array();
    for (const auto& [id, edge] : project.edges) {
        edges_arr.push_back(edge_to_json(edge));
    }
    graph["edges"] = edges_arr;
    if (!write_text(dir / "graph.json", graph.dump(2) + "\n", error_out)) return false;

    // 3. blocks/<id>.json（并清理已删除的陈旧文件）
    for (const auto& [id, blk] : project.blocks) {
        if (!write_text(dir / "blocks" / path_from_utf8(id + ".json"), block_to_json(blk).dump(2) + "\n", error_out)) return false;
    }
    cleanup_stale_json_files(dir / "blocks", project.blocks);

    // 4. characters/<id>.json
    for (const auto& [id, ch] : project.characters) {
        if (!write_text(dir / "characters" / path_from_utf8(id + ".json"), character_to_json(ch).dump(2) + "\n", error_out)) return false;
    }
    cleanup_stale_json_files(dir / "characters", project.characters);

    // 5. locations/<id>.json
    for (const auto& [id, loc] : project.locations) {
        if (!write_text(dir / "locations" / path_from_utf8(id + ".json"), location_to_json(loc).dump(2) + "\n", error_out)) return false;
    }
    cleanup_stale_json_files(dir / "locations", project.locations);

    // 6. settings/<id>.json（物件设定及其他设定）
    for (const auto& [id, st] : project.settings) {
        if (!write_text(dir / "settings" / path_from_utf8(id + ".json"), setting_to_json(st).dump(2) + "\n", error_out)) return false;
    }
    cleanup_stale_json_files(dir / "settings", project.settings);

    return true;
}

bool ProjectStore::load(const std::filesystem::path& dir, NovelProject& out_project, std::string* error_out) {
    namespace fs = std::filesystem;
    try {
        out_project = NovelProject{};
        std::string raw;
        if (!read_text(dir / "project.json", raw, error_out)) return false;
        JsonValue meta = JsonValue::parse(raw);
        out_project.project_id = meta.at_or_null("project_id").as_string();
        out_project.title = meta.at_or_null("title").as_string("未命名小说");
        out_project.author = meta.at_or_null("author").as_string();
        out_project.global_style_prompt = meta.at_or_null("global_style_prompt").as_string();
        const auto& ai = meta.at_or_null("ai_config");
        if (ai.is_object()) {
            out_project.ai_config.provider = ai.at_or_null("provider").as_string(out_project.ai_config.provider);
            out_project.ai_config.base_url = ai.at_or_null("base_url").as_string(out_project.ai_config.base_url);
            out_project.ai_config.model = ai.at_or_null("model").as_string(out_project.ai_config.model);
            out_project.ai_config.thinking_level = ai.at_or_null("thinking_level").as_string(out_project.ai_config.thinking_level);
            out_project.ai_config.temperature = ai.at_or_null("temperature").as_double(0.8);
            out_project.ai_config.max_context_tokens = ai.at_or_null("max_context_tokens").as_int(12000);
            out_project.ai_config.upstream_tail_chars = ai.at_or_null("upstream_tail_chars").as_int(600);
            out_project.ai_config.max_chat_context_tokens = ai.at_or_null("max_chat_context_tokens").as_int(8000);
        }

        if (fs::exists(dir / "graph.json")) {
            if (!read_text(dir / "graph.json", raw, error_out)) return false;
            JsonValue graph = JsonValue::parse(raw);
            for (const auto& e_json : graph.at_or_null("edges").as_array()) {
                GraphEdge e = edge_from_json(e_json);
                if (!e.id.empty()) out_project.edges[e.id] = std::move(e);
            }
        }

        if (fs::exists(dir / "blocks")) {
            for (const auto& entry : fs::directory_iterator(dir / "blocks")) {
                if (entry.path().extension() != ".json") continue;
                if (!read_text(entry.path(), raw, error_out)) return false;
                StoryBlock b = block_from_json(JsonValue::parse(raw));
                if (!b.id.empty()) out_project.blocks[b.id] = std::move(b);
            }
        }

        if (fs::exists(dir / "characters")) {
            for (const auto& entry : fs::directory_iterator(dir / "characters")) {
                if (entry.path().extension() != ".json") continue;
                if (!read_text(entry.path(), raw, error_out)) return false;
                Character c = character_from_json(JsonValue::parse(raw));
                if (!c.id.empty()) out_project.characters[c.id] = std::move(c);
            }
        }

        if (fs::exists(dir / "locations")) {
            for (const auto& entry : fs::directory_iterator(dir / "locations")) {
                if (entry.path().extension() != ".json") continue;
                if (!read_text(entry.path(), raw, error_out)) return false;
                Location loc = location_from_json(JsonValue::parse(raw));
                if (!loc.id.empty()) out_project.locations[loc.id] = std::move(loc);
            }
        }

        if (fs::exists(dir / "settings")) {
            for (const auto& entry : fs::directory_iterator(dir / "settings")) {
                if (entry.path().extension() != ".json") continue;
                if (!read_text(entry.path(), raw, error_out)) return false;
                LoreSetting st = setting_from_json(JsonValue::parse(raw));
                if (!st.id.empty()) out_project.settings[st.id] = std::move(st);
            }
        }

        return true;
    } catch (const std::exception& ex) {
        if (error_out) *error_out = std::string("JSON parse error: ") + ex.what();
        return false;
    }
}

} // namespace storygraph
