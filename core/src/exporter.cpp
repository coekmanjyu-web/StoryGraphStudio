#include "storygraph/exporter.hpp"
#include "storygraph/utf8_path.hpp"

#include <algorithm>
#include <fstream>
#include <set>
#include <sstream>

namespace storygraph {
namespace {

void render_block_md(
    const NovelProject& project,
    const std::string& block_id,
    int heading_level,
    bool include_summaries,
    std::set<std::string>& visited,
    std::ostringstream& out) {
    if (!visited.insert(block_id).second) return;
    auto it = project.blocks.find(block_id);
    if (it == project.blocks.end()) return;
    const StoryBlock& blk = it->second;

    int clamped_level = std::clamp(heading_level, 2, 6);
    out << std::string(static_cast<size_t>(clamped_level), '#') << " " << blk.title << "\n\n";

    std::string eff_sum = blk.effective_summary();
    std::string eff_con = blk.effective_content();
    if (include_summaries && !StoryBlock::is_blank_text(eff_sum)) {
        out << "> **剧情简述**：" << eff_sum << "\n\n";
    }
    if (!StoryBlock::is_blank_text(eff_con)) {
        out << eff_con << "\n\n";
    }

    for (const auto& child_id : blk.children_ids) {
        render_block_md(project, child_id, heading_level + 1, include_summaries, visited, out);
    }
}

void render_block_txt(
    const NovelProject& project,
    const std::string& block_id,
    std::set<std::string>& visited,
    std::ostringstream& out) {
    if (!visited.insert(block_id).second) return;
    auto it = project.blocks.find(block_id);
    if (it == project.blocks.end()) return;
    const StoryBlock& blk = it->second;

    out << blk.title << "\n\n";
    std::string eff_con = blk.effective_content();
    if (!StoryBlock::is_blank_text(eff_con)) {
        out << eff_con << "\n\n";
    }
    for (const auto& child_id : blk.children_ids) {
        render_block_txt(project, child_id, visited, out);
    }
}

std::vector<std::string> sorted_roots(const NovelProject& project) {
    auto roots = project.root_block_ids();
    std::sort(roots.begin(), roots.end(), [&](const std::string& a, const std::string& b) {
        const auto& ba = project.blocks.at(a);
        const auto& bb = project.blocks.at(b);
        if (ba.order_index != bb.order_index) return ba.order_index < bb.order_index;
        return ba.id < bb.id;
    });
    return roots;
}

} // namespace

std::string Exporter::to_markdown(const NovelProject& project, bool include_summaries) {
    std::ostringstream out;
    out << "# " << project.title << "\n\n";
    if (!project.author.empty()) {
        out << "作者：" << project.author << "\n\n";
    }
    std::set<std::string> visited;
    for (const auto& root_id : sorted_roots(project)) {
        render_block_md(project, root_id, 2, include_summaries, visited, out);
    }
    if (include_summaries && !project.settings.empty()) {
        out << "## 附录：物件与其他设定\n\n";
        std::vector<const LoreSetting*> ordered;
        ordered.reserve(project.settings.size());
        for (const auto& [_, st] : project.settings) ordered.push_back(&st);
        std::sort(ordered.begin(), ordered.end(), [](const LoreSetting* a, const LoreSetting* b) {
            if (a->kind != b->kind) return a->kind < b->kind;
            if (a->order_index != b->order_index) return a->order_index < b->order_index;
            return a->id < b->id;
        });
        for (const auto* st : ordered) {
            bool is_item = (LoreSetting::normalize_kind(st->kind) == "item");
            out << "### [" << (is_item ? "物件设定" : "其他设定");
            if (!st->category.empty()) out << " · " << st->category;
            out << "] " << st->name << "\n\n";
            if (!st->function_summary.empty()) {
                out << "- **核心功能/规则**：" << st->function_summary << "\n";
            }
            if (!st->holder_ids.empty() || !st->holder_notes.empty()) {
                out << "- **" << (is_item ? "持有者" : "关联人物") << "**：";
                bool first = true;
                for (const auto& hid : st->holder_ids) {
                    auto cit = project.characters.find(hid);
                    if (cit == project.characters.end()) continue;
                    if (!first) out << "、";
                    out << cit->second.name;
                    first = false;
                }
                if (!st->holder_notes.empty()) {
                    if (!first) out << "（" << st->holder_notes << "）";
                    else out << st->holder_notes;
                }
                out << "\n";
            }
            if (!st->location_id.empty()) {
                auto lit = project.locations.find(st->location_id);
                if (lit != project.locations.end()) {
                    out << "- **所在/关联地点**：" << lit->second.name << "\n";
                }
            }
            if (!st->description.empty()) {
                out << "- **详细设定**：" << st->description << "\n";
            }
            out << "\n";
        }
    }
    return out.str();
}

std::string Exporter::to_plain_text(const NovelProject& project) {
    std::ostringstream out;
    out << project.title << "\n";
    if (!project.author.empty()) out << "作者：" << project.author << "\n";
    out << "\n";
    std::set<std::string> visited;
    for (const auto& root_id : sorted_roots(project)) {
        render_block_txt(project, root_id, visited, out);
    }
    return out.str();
}

bool Exporter::export_markdown_file(
    const NovelProject& project,
    const std::filesystem::path& output_path,
    bool include_summaries,
    std::string* error_out) {
    std::ofstream ofs(output_path, std::ios::binary);
    if (!ofs) {
        if (error_out) *error_out = "Failed to open export path: " + path_to_utf8(output_path);
        return false;
    }
    ofs << to_markdown(project, include_summaries);
    if (!ofs.good()) {
        if (error_out) *error_out = "Failed while writing export path: " + path_to_utf8(output_path);
        return false;
    }
    return true;
}

bool Exporter::export_plain_text_file(
    const NovelProject& project,
    const std::filesystem::path& output_path,
    std::string* error_out) {
    std::ofstream ofs(output_path, std::ios::binary);
    if (!ofs) {
        if (error_out) *error_out = "Failed to open export path: " + path_to_utf8(output_path);
        return false;
    }
    ofs << to_plain_text(project);
    if (!ofs.good()) {
        if (error_out) *error_out = "Failed while writing export path: " + path_to_utf8(output_path);
        return false;
    }
    return true;
}

} // namespace storygraph
