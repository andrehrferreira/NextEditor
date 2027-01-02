#if !defined(_WIN32)

#include "nexthost/keep/keeper.h"
#include "remote/kept_pipe.h"
#include <atomic>
#include <chrono>
#include <csignal>
#include <thread>
#include <unistd.h>

namespace next::keep {

int RunKeeper(const KeeperOptions& options) {
    void* place = KeptPipe::Place(options.id, true);
    if (!place) return 1;
    KeptPipe pipe(place);
    const auto idleLimit = std::chrono::duration<double>(options.idle > 0 ? options.idle : 7200.0);
    auto lastSeen = std::chrono::steady_clock::now();

    for (;;) {
        if (options.owner > 0 && ::kill(static_cast<pid_t>(options.owner), 0) != 0) break;
        if (std::chrono::steady_clock::now() - lastSeen > idleLimit) break;
        if (!pipe.WaitForWindow()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }
        lastSeen = std::chrono::steady_clock::now();
        while (auto line = pipe.ReadLine()) {
            lastSeen = std::chrono::steady_clock::now();
            std::string_view view = *line;
            const std::string_view word = TakeWord(view);
            if (word == "kill" || word == "stop") {
                pipe.Write("ended 0\n");
                return 0;
            }
            if (word == "ping") {
                pipe.Write("pong\n");
            }
        }
    }
    return 0;
}

} // namespace next::keep

#endif
