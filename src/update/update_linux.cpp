#if !defined(_WIN32)

#include "update/update.h"
#include "platform/files.h"
#include "platform/process.h"
#include <cstdlib>
#include <format>
#include <unistd.h>

namespace next {

namespace fs = std::filesystem;

std::string EmptyArgument(int number) {
    return number <= 1 ? "--empty" : std::format("--empty={}", number);
}

int EmptyNumber(std::string_view argument) {
    if (argument == "--empty") return 1;
    if (argument.starts_with("--empty=")) {
        const std::string rest(argument.substr(8));
        const int n = std::atoi(rest.c_str());
        return n > 0 ? n : 0;
    }
    return 0;
}

fs::path AppFolder() { return {}; }
bool OpenInstalled(const std::vector<std::string>& /*arguments*/) { return false; }
void LeaveCurrentFolder() {}

WindowEntry::~WindowEntry() {
    if (!m_isKept && !m_file.empty()) {
        std::error_code ec;
        fs::remove(m_file, ec);
    }
}

bool WindowEntry::Take(fs::path& folder, const Start& start) {
    m_number = start.number > 0 ? start.number : 1;
    m_isNew = start.isNew;
    m_opened = folder.empty() ? (m_number <= 1 ? std::string{} : EmptyArgument(m_number)) : PathText(folder);
    if (!m_store.empty() && !start.isHidden) {
        std::error_code ec;
        fs::create_directories(m_store / kWindowsFolder, ec);
        m_file = m_store / kWindowsFolder / std::to_string(::getpid());
        WriteWhole(m_file, m_opened);
    }
    return true;
}

void ForgetWindow(const fs::path& store, unsigned long process) {
    if (store.empty() || process == 0) return;
    std::error_code ec;
    fs::remove(store / kWindowsFolder / std::to_string(process), ec);
}

bool ShowOwnWindow() { return false; }

void Updates::Open(const fs::path& store, std::vector<std::string> carried, std::string opened) {
    m_store = store;
    m_carried = std::move(carried);
    m_opened = std::move(opened);
}

void Updates::Update(double now) { m_nextLook = now; }
void Updates::RestartInto(App& /*app*/, const Source& /*source*/) {}
void SayReady(const std::string& /*name*/) {}

} // namespace next

#endif
