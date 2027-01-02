#if !defined(_WIN32)

#include "platform/guard.h"
#include "platform/programs.h"
#include <csignal>
#include <fstream>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

namespace next {
namespace {

class LinuxGuardSenses final : public GuardSenses {
public:
    GuardLook Look(void* /*agents*/, double late, bool withPrograms) override {
        GuardLook look;
        look.late = late;
        std::ifstream meminfo("/proc/meminfo");
        std::string key;
        unsigned long long value = 0;
        std::string unit;
        unsigned long long memTotal = 0, memAvail = 0;
        while (meminfo >> key >> value >> unit) {
            if (key == "MemTotal:") memTotal = value * 1024;
            else if (key == "MemAvailable:") memAvail = value * 1024;
        }
        if (memTotal > 0) {
            look.memory = static_cast<double>(memTotal);
            look.free = static_cast<double>(memAvail);
            look.promise = static_cast<double>(memTotal - memAvail);
        }
        if (withPrograms) {
            for (const Program& p : ReadPrograms()) {
                if (p.id == static_cast<unsigned long>(::getpid())) continue;
                GuardProgram gp;
                gp.id = p.id;
                gp.parent = p.parent;
                gp.name = p.name;
                gp.memory = static_cast<double>(p.memory);
                gp.worked = p.worked;
                gp.born = p.born;
                look.programs.push_back(std::move(gp));
            }
        }
        return look;
    }
};

} // namespace

std::unique_ptr<GuardSenses> SensesOfComputer() {
    return std::make_unique<LinuxGuardSenses>();
}

std::unique_ptr<GuardSenses> SensesFromFile(const std::filesystem::path&) { return {}; }

std::string EndProgramOf(void* /*agents*/, const GuardProgram& program) {
    if (program.id == 0 || program.id == static_cast<unsigned long>(::getpid())) return "Refusing to end invalid process";
    if (::kill(static_cast<pid_t>(program.id), SIGTERM) != 0) return "Could not signal process";
    return {};
}

struct Guard::State {
    GuardLimits limits;
    std::vector<GuardNotice> unread;
    std::vector<GuardNotice> fresh;
};

Guard::Guard() : m_state(std::make_unique<State>()) {}
Guard::~Guard() = default;

void Guard::Open(const std::string&, const GuardLimits& limits, std::unique_ptr<GuardSenses>, std::function<void(std::string_view)>) {
    m_state->limits = limits;
}

void Guard::Update(const GuardLimits& limits) {
    m_state->limits = limits;
}

void Guard::Close() {}

std::vector<GuardNotice> Guard::TakeNew() {
    auto out = std::move(m_state->fresh);
    m_state->fresh.clear();
    return out;
}

std::vector<GuardNotice> Guard::Unread() const { return m_state->unread; }
void Guard::CloseNotices() { m_state->unread.clear(); }
std::string Guard::TakeWord(unsigned long, const std::string&) { return {}; }

Guard& GetGuard() {
    static Guard instance;
    return instance;
}

} // namespace next

#endif
