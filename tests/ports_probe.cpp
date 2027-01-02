/// Opens the ports of a container for test_ports.py: ports_probe <docker> <container> <folder of nextbox> <devcontainer.json> [context].
/// It writes a line of JSON at each change, and takes lines: open <inside> [here], close <inside>, run <name>, end, quit.
#include "machines/ports.h"
#include "platform/files.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

namespace {

using namespace next;

void Tell(const Json& event) {
    std::puts(event.dump(-1, ' ', false, Json::error_handler_t::replace).c_str());
    std::fflush(stdout);
}

/// `news` was taken before the list, as the window does.
Json Now(ContainerPorts& ports, const std::set<std::string>& runs, const std::vector<unsigned short>& news) {
    constexpr const char* kEnds[] = {"none", "ending", "ended", "left"};
    Json list = Json::object(), ends = Json::object();
    for (const ContainerPort& each : ports.List())
        list[std::to_string(each.inside)] = {{"here", each.here}, {"label", each.label}, {"isInside", each.isInside}, {"isOfFile", each.isOfFile}, {"problem", each.problem}};
    for (const std::string& run : runs) ends[run] = kEnds[static_cast<int>(ports.EndOf(run))];
    return {{"isReady", ports.IsReady()}, {"isOver", ports.IsOver()}, {"problem", ports.Problem()}, {"ports", list}, {"news", news}, {"runs", ends}};
}

} // namespace

int main(int count, char** words) {
    if (count < 5) return 2;
    PortRules rules;
    std::vector<std::string> notUsed;
    rules.Add(Json::parse(ReadFile(PathFrom(words[4]))), notUsed);
    Tell({{"notUsed", notUsed}});

    std::mutex mutex;
    std::set<std::string> runs;
    std::atomic<bool> isOver = false;
    auto ports = std::make_unique<ContainerPorts>();
    ports->Start({.docker = PathFrom(words[1]), .context = count > 5 ? words[5] : "", .container = words[2], .programs = PathFrom(words[3])}, rules);
    std::thread teller([&] {
        bool hadNews = false; // without a rest until then: news that came before their port would be there for less than a millisecond
        for (unsigned long long told = 0; !isOver; std::this_thread::sleep_for(std::chrono::milliseconds(hadNews ? 5 : 0))) {
            const std::scoped_lock lock(mutex);
            if (!ports) continue;
            const std::vector<unsigned short> news = ports->TakeNews();
            if (news.empty() && ports->Changes() == told) continue;
            hadNews |= !news.empty();
            told = ports->Changes();
            Tell(Now(*ports, runs, news));
        }
    });
    for (std::string line, word, name; std::getline(std::cin, line);) {
        std::istringstream all(line);
        all >> word;
        unsigned short inside = 0, here = 0;
        const std::scoped_lock lock(mutex);
        if (word == "quit") break;
        if (word == "run") all >> name, runs.insert(name), ports->EndRun(name);
        else if (word == "end") ports.reset(), Tell({{"isGone", true}});
        else if (all >> inside) all >> here, word == "open" ? ports->Open(inside, here) : ports->Close(inside);
    }
    isOver = true;
    teller.join();
}
