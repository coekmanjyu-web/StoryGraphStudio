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
    static bool save(const NovelProject& project, const std::filesystem::path& dir, std::string* error_out = nullptr);
    static bool load(const std::filesystem::path& dir, NovelProject& out_project, std::string* error_out = nullptr);
};

} // namespace storygraph
