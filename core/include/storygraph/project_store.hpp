#pragma once

#include "storygraph/models.hpp"
#include <filesystem>
#include <string>

namespace storygraph {

// Git 友好的分文件持久化：
// <project_dir>/
//   project.json
//   graph.json
//   blocks/<id>.json
//   characters/<id>.json
//   locations/<id>.json
class ProjectStore {
public:
    // 原子写盘（写同目录临时文件 -> flush/fsync -> 原子替换），防止断电/崩溃截断毁稿
    static bool atomic_write_text_file(const std::filesystem::path& target, const std::string& content, std::string* error_out = nullptr);

    static bool save(const NovelProject& project, const std::filesystem::path& dir, std::string* error_out = nullptr);
    static bool load(const std::filesystem::path& dir, NovelProject& out_project, std::string* error_out = nullptr);
};

} // namespace storygraph
