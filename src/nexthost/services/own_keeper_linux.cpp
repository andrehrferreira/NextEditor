#if !defined(_WIN32)

#include "nexthost/services/own_keeper.h"
#include "platform/files.h"
#include "platform/json_text.h"
#include "platform/process.h"
#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace next::services::own {
namespace {

namespace fs = std::filesystem;
constexpr int kNotKept = 2;

} // namespace

bool IsKept(const fs::path& folder) {
    const fs::path alive = folder / kAlive;
    const int fd = ::open(alive.c_str(), O_RDWR, 0600);
    if (fd < 0) return false;
    const bool locked = ::flock(fd, LOCK_EX | LOCK_NB) != 0;
    if (!locked) ::flock(fd, LOCK_UN);
    ::close(fd);
    return locked;
}

int RunKeeper(const fs::path& folder) {
    std::error_code ec;
    fs::create_directories(folder, ec);
    const fs::path alive = folder / kAlive;
    const int lockFd = ::open(alive.c_str(), O_CREAT | O_RDWR, 0600);
    if (lockFd < 0) return kNotKept;
    if (::flock(lockFd, LOCK_EX | LOCK_NB) != 0) {
        ::close(lockFd);
        return kNotKept;
    }
    if (fs::exists(folder / kEnded, ec) || fs::exists(folder / kStop, ec)) {
        ::flock(lockFd, LOCK_UN);
        ::close(lockFd);
        return kNotKept;
    }

    const Json run = Json::parse(ReadFile(folder / kRun), nullptr, false);
    if (!run.is_object() || !run.contains("program")) {
        ::flock(lockFd, LOCK_UN);
        ::close(lockFd);
        return 1;
    }

    const fs::path program = PathFrom(run.at("program").get<std::string>());
    const std::vector<std::string> args = run.contains("arguments") && run["arguments"].is_array() ? run["arguments"].get<std::vector<std::string>>() : std::vector<std::string>{};
    const fs::path workDir = run.contains("folder") && run["folder"].is_string() ? PathFrom(run["folder"].get<std::string>()) : folder;
    const double minutes = run.contains("minutes") && run["minutes"].is_number() ? run["minutes"].get<double>() : 30.0;
    const auto endsAt = std::chrono::steady_clock::now() + std::chrono::duration<double>(minutes * 60.0);

    const std::string progStr = program.string();
    const std::string dirStr = workDir.string();
    const pid_t pid = ::fork();
    if (pid < 0) {
        ::flock(lockFd, LOCK_UN);
        ::close(lockFd);
        return 1;
    }
    if (pid == 0) {
        ::setpgid(0, 0);
        if (!dirStr.empty() && ::chdir(dirStr.c_str()) != 0) _exit(126);
        std::vector<char*> argv;
        argv.push_back(const_cast<char*>(progStr.c_str()));
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        ::execv(progStr.c_str(), argv.data());
        _exit(127);
    }

    int status = 0;
    bool stopped = false, timedOut = false, exited = false;
    while (!exited) {
        const pid_t r = ::waitpid(pid, &status, WNOHANG);
        if (r == pid) {
            exited = true;
            break;
        }
        if (fs::exists(folder / kStop, ec)) {
            stopped = true;
            break;
        }
        if (std::chrono::steady_clock::now() >= endsAt) {
            timedOut = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (!exited) {
        ::kill(-pid, SIGTERM);
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        ::kill(-pid, SIGKILL);
        ::waitpid(pid, &status, 0);
    }
    const int code = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    WriteWhole(folder / kEnded, Json{{"code", code}, {"stopped", stopped}, {"timedOut", timedOut}}.dump());
    ::flock(lockFd, LOCK_UN);
    ::close(lockFd);
    fs::remove(alive, ec);
    return 0;
}

} // namespace next::services::own

#endif
