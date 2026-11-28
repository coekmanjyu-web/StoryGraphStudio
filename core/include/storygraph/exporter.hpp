#pragma once

#include "storygraph/models.hpp"
#include <filesystem>
#include <string>

namespace storygraph {

class Exporter {
public:
    // 按章节大块与嵌套子块顺序拼接导出为 Markdown（适合进一步转 EPUB/DOCX）
    static std::string to_markdown(const NovelProject& project, bool include_summaries = false);

    // 导出纯文本小说正文
    static std::string to_plain_text(const NovelProject& project);

    static bool export_markdown_file(
        const NovelProject& project,
        const std::filesystem::path& output_path,
        bool include_summaries = false,
        std::string* error_out = nullptr);

    static bool export_plain_text_file(
        const NovelProject& project,
        const std::filesystem::path& output_path,
        std::string* error_out = nullptr);
};

} // namespace storygraph
