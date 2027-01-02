#if !defined(_WIN32)

#include "platform/files.h"
#include "platform/process.h"
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

bool IsAlive(unsigned long pid) {
    return pid > 0 && ::kill(static_cast<pid_t>(pid), 0) == 0;
}

bool WaitForExit(unsigned long pid, std::chrono::seconds limit) {
    const auto end = std::chrono::steady_clock::now() + limit;
    while (IsAlive(pid) && std::chrono::steady_clock::now() < end) {
        std::this_thread::sleep_for(100ms);
    }
    return !IsAlive(pid);
}

void LaunchDetached(const fs::path& program, const std::vector<std::string>& args) {
    if (program.empty()) return;
    const pid_t pid = ::fork();
    if (pid != 0) return;
    ::setsid();
    std::vector<char*> argv;
    const std::string prog = program.string();
    argv.push_back(const_cast<char*>(prog.c_str()));
    for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    ::execv(prog.c_str(), argv.data());
    _exit(127);
}

} // namespace

int main(int argc, char** argv) {
    fs::path app, from, program;
    unsigned long editorPid = 0;
    std::string folder;
    std::vector<std::string> extra;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--app" && i + 1 < argc) app = argv[++i];
        else if (arg == "--from" && i + 1 < argc) from = argv[++i];
        else if (arg == "--program" && i + 1 < argc) program = argv[++i];
        else if (arg == "--editor" && i + 1 < argc) editorPid = std::strtoul(argv[++i], nullptr, 10);
        else if (arg == "--folder" && i + 1 < argc) folder = argv[++i];
        else extra.push_back(arg);
    }

    if (editorPid > 0 && !WaitForExit(editorPid, 30s)) {
        std::cerr << "nextupdate: editor did not close in time\n";
        return 1;
    }

    std::error_code ec;
    if (!app.empty() && !from.empty() && fs::exists(from, ec)) {
        const fs::path current = app / "current";
        const fs::path previous = app / "previous";
        if (fs::exists(previous, ec)) fs::remove_all(previous, ec);
        if (fs::exists(current, ec)) {
            fs::rename(current, previous, ec);
            if (ec) {
                std::cerr << "nextupdate: failed to back up current build: " << ec.message() << '\n';
                return 1;
            }
        }
        fs::rename(from, current, ec);
        if (ec) {
            if (fs::exists(previous, ec)) fs::rename(previous, current, ec);
            std::cerr << "nextupdate: failed to install new build: " << ec.message() << '\n';
            return 1;
        }
        program = current / "nexteditor";
    }

    if (!folder.empty()) extra.insert(extra.begin(), folder);
    LaunchDetached(program, extra);
    return 0;
}

#endif
