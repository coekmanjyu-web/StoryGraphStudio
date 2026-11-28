#include "storygraph/git_manager.hpp"
#include "storygraph/utf8_path.hpp"

#include <array>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cstdio>
#endif

namespace storygraph {
namespace {

std::string trim(const std::string& s) {
    size_t start = s.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) return "";
    size_t end = s.find_last_not_of(" \t\r\n");
    return s.substr(start, end - start + 1);
}

#ifdef _WIN32
std::wstring quote_win_arg(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        return arg;
    }
    std::wstring out = L"\"";
    for (size_t i = 0; i < arg.size(); ++i) {
        size_t bs = 0;
        while (i < arg.size() && arg[i] == L'\\') {
            ++bs;
            ++i;
        }
        if (i == arg.size()) {
            out.append(bs * 2, L'\\');
            break;
        } else if (arg[i] == L'"') {
            out.append(bs * 2 + 1, L'\\');
            out.push_back(L'"');
        } else {
            out.append(bs, L'\\');
            out.push_back(arg[i]);
        }
    }
    out.push_back(L'"');
    return out;
}
#else
std::string escape_posix_arg(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') out += "'\\''";
        else out.push_back(c);
    }
    out.push_back('\'');
    return out;
}
#endif

} // namespace

GitManager::GitManager(std::filesystem::path repo_dir) : repo_dir_(std::move(repo_dir)) {}

int GitManager::run_git_args(const std::vector<std::string>& args, std::string& stdout_out) const {
    stdout_out.clear();

#ifdef _WIN32
    std::wstring cmd = L"git.exe -c core.quotepath=false -c i18n.commitEncoding=utf-8 -c i18n.logOutputEncoding=utf-8 -C ";
    cmd += quote_win_arg(repo_dir_.wstring());
    for (const auto& arg : args) {
        cmd.push_back(L' ');
        cmd += quote_win_arg(utf8_to_wide(arg));
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    sa.lpSecurityDescriptor = nullptr;

    HANDLE hRead = nullptr;
    HANDLE hWrite = nullptr;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0)) {
        stdout_out = "Failed to create pipe for git process.";
        return -1;
    }
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    HANDLE hNul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;
    si.hStdInput = (hNul != INVALID_HANDLE_VALUE) ? hNul : nullptr;

    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(
        nullptr,
        cmd.data(),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW,
        nullptr,
        nullptr,
        &si,
        &pi);

    CloseHandle(hWrite);
    if (hNul != INVALID_HANDLE_VALUE) CloseHandle(hNul);

    if (!ok) {
        DWORD err = GetLastError();
        CloseHandle(hRead);
        stdout_out = "Failed to launch git.exe (Win32 error " + std::to_string(err) + "). Please ensure Git is installed and in PATH.";
        return -1;
    }

    std::array<char, 1024> buf{};
    DWORD bytes_read = 0;
    while (ReadFile(hRead, buf.data(), static_cast<DWORD>(buf.size()), &bytes_read, nullptr) && bytes_read > 0) {
        stdout_out.append(buf.data(), bytes_read);
    }
    CloseHandle(hRead);

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return static_cast<int>(exit_code);
#else
    std::ostringstream cmd;
    cmd << "git -c core.quotepath=false -c i18n.commitEncoding=utf-8 -c i18n.logOutputEncoding=utf-8 -C "
        << escape_posix_arg(path_to_utf8(repo_dir_));
    for (const auto& arg : args) {
        cmd << " " << escape_posix_arg(arg);
    }
    cmd << " 2>&1";

    FILE* pipe = popen(cmd.str().c_str(), "r");
    if (!pipe) return -1;

    std::array<char, 512> buf{};
    while (fgets(buf.data(), static_cast<int>(buf.size()), pipe) != nullptr) {
        stdout_out += buf.data();
    }
    return pclose(pipe);
#endif
}

bool GitManager::is_repo() const {
    std::error_code ec;
    return std::filesystem::exists(repo_dir_ / ".git", ec);
}

namespace {
void ensure_workspace_gitignore(const std::filesystem::path& repo_dir) {
    std::error_code ec;
    auto gi = repo_dir / ".gitignore";
    std::string content;
    if (std::filesystem::exists(gi, ec)) {
        std::ifstream ifs(gi, std::ios::binary);
        if (ifs) {
            std::ostringstream oss;
            oss << ifs.rdbuf();
            content = oss.str();
        }
    }
    const char* required[] = {
        ".storygraph_local.json",
        ".storygraph_backups/",
        ".env",
        "*.tmp",
        "*.tmp.*",
    };
    bool modified = !std::filesystem::exists(gi, ec);
    for (const char* line : required) {
        if (content.find(line) == std::string::npos) {
            if (!content.empty() && content.back() != '\n') content.push_back('\n');
            content += line;
            content.push_back('\n');
            modified = true;
        }
    }
    if (modified) {
        std::ofstream ofs(gi, std::ios::binary | std::ios::trunc);
        if (ofs) ofs << content;
    }
}
} // namespace

bool GitManager::init_repo(std::string* output) const {
    std::error_code ec;
    std::filesystem::create_directories(repo_dir_, ec);
    std::string out;
    int rc = run_git_args({"init"}, out);
    if (rc == 0) {
        std::string tmp;
        if (run_git_args({"config", "--get", "user.name"}, tmp) != 0 || trim(tmp).empty()) {
            run_git_args({"config", "user.name", "StoryGraph Author"}, tmp);
        }
        if (run_git_args({"config", "--get", "user.email"}, tmp) != 0 || trim(tmp).empty()) {
            run_git_args({"config", "user.email", "author@storygraph.local"}, tmp);
        }
        ensure_workspace_gitignore(repo_dir_);
    }
    if (output) *output = out;
    return rc == 0;
}

bool GitManager::snapshot(const std::string& message, std::string* output) const {
    ensure_workspace_gitignore(repo_dir_);
    std::string out1, out2;
    int rc1 = run_git_args({"add", "-A"}, out1);
    if (rc1 != 0) {
        if (output) *output = out1;
        return false;
    }
    int rc2 = run_git_args({"commit", "-m", message}, out2);
    if (output) {
        std::string combined = out1 + out2;
        if (rc2 != 0 && (combined.find("nothing to commit") != std::string::npos ||
                          combined.find("nothing added to commit") != std::string::npos)) {
            *output = "当前工作区与上次快照一致，暂无新改动";
        } else {
            *output = combined;
        }
    }
    return rc2 == 0;
}

bool GitManager::create_and_switch_branch(const std::string& branch_name, std::string* output) const {
    std::string out;
    int rc = run_git_args({"checkout", "-b", branch_name}, out);
    if (output) *output = out;
    return rc == 0;
}

bool GitManager::switch_branch(const std::string& branch_name, std::string* output) const {
    std::string out;
    int rc = run_git_args({"checkout", branch_name}, out);
    if (output) *output = out;
    return rc == 0;
}

std::string GitManager::current_branch() const {
    std::string out;
    if (run_git_args({"rev-parse", "--abbrev-ref", "HEAD"}, out) == 0) {
        std::string b = trim(out);
        if (!b.empty() && b != "HEAD") return b;
    }
    if (run_git_args({"symbolic-ref", "--short", "HEAD"}, out) == 0) {
        return trim(out);
    }
    return "";
}

std::vector<std::string> GitManager::list_branches() const {
    std::string out;
    std::vector<std::string> branches;
    if (run_git_args({"branch", "--format=%(refname:short)"}, out) != 0) return branches;
    std::istringstream iss(out);
    std::string line;
    while (std::getline(iss, line)) {
        std::string t = trim(line);
        if (!t.empty()) branches.push_back(t);
    }
    return branches;
}

std::vector<GitCommitInfo> GitManager::recent_commits(int limit) const {
    std::string out;
    std::vector<GitCommitInfo> commits;
    if (run_git_args({"log", "-n", std::to_string(limit), "--pretty=format:%h|%ad|%s", "--date=short"}, out) != 0) {
        return commits;
    }

    std::istringstream iss(out);
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t p1 = line.find('|');
        size_t p2 = (p1 == std::string::npos) ? std::string::npos : line.find('|', p1 + 1);
        if (p1 == std::string::npos || p2 == std::string::npos) continue;
        commits.push_back({line.substr(0, p1), line.substr(p1 + 1, p2 - p1 - 1), line.substr(p2 + 1)});
    }
    return commits;
}

} // namespace storygraph
