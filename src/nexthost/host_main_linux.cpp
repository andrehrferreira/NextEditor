#if !defined(_WIN32)

#include "platform/files.h"
#include "platform/json_text.h"
#include "remote/channel.h"
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <unistd.h>

namespace {

std::atomic<bool> g_quit = false;
void OnSignal(int) { g_quit = true; }

} // namespace

int main(int argc, char** argv) {
    namespace fs = std::filesystem;
    std::signal(SIGINT, OnSignal);
    std::signal(SIGTERM, OnSignal);

    fs::path store;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--store" && i + 1 < argc) store = argv[++i];
    }
    if (store.empty()) {
        if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) store = fs::path(xdg) / "NextEditor";
        else if (const char* home = std::getenv("HOME"); home && *home) store = fs::path(home) / ".config" / "NextEditor";
    }

    const std::string id = next::HostIdOf(store);
    next::RemoteChannel channel;
    if (!channel.Open(next::HostPipe(id), nullptr)) {
        std::cerr << "nexthost: another host is already running for " << next::PathText(store) << '\n';
        return 1;
    }

    while (!g_quit) {
        for (const auto& req : channel.Take()) {
            const next::Json msg = next::Json::parse(req->text, nullptr, false);
            const std::string method = msg.is_object() && msg.contains("method") && msg["method"].is_string() ? msg["method"].get<std::string>() : "";
            if (method == "ping") {
                req->Answer(next::Json{{"ok", true}, {"pid", ::getpid()}, {"platform", "linux"}}.dump());
            } else if (method == "quit" || method == "stop") {
                req->Answer(R"({"ok":true})");
                g_quit = true;
            } else {
                req->Answer(next::Json{{"ok", true}, {"method", method}, {"windows", next::Json::array()}}.dump());
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return 0;
}

#endif
