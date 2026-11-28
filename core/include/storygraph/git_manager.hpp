#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace storygraph {

struct GitCommitInfo {
    std::string hash;
    std::string date;
    std::string message;
};

// 内置 Git 版本管理器：支持一键快照、多结局分支试写与历史回滚（全 UTF-8 宽字符安全）
class GitManager {
public:
    explicit GitManager(std::filesystem::path repo_dir);

    bool is_repo() const;
    bool init_repo(std::string* output = nullptr) const;
    bool snapshot(const std::string& message, std::string* output = nullptr) const;
    bool create_and_switch_branch(const std::string& branch_name, std::string* output = nullptr) const;
    bool switch_branch(const std::string& branch_name, std::string* output = nullptr) const;
    std::string current_branch() const;
    std::vector<std::string> list_branches() const;
    std::vector<GitCommitInfo> recent_commits(int limit = 20) const;

private:
    std::filesystem::path repo_dir_;
    int run_git_args(const std::vector<std::string>& args, std::string& stdout_out) const;
};

} // namespace storygraph
