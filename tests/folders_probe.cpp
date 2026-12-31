// Works on the folders of invented projects without the editor: storage/folders.cpp. Built by tests/test_storage_folders.py.
// The input is one JSON, a list of words:
//   <project> <temporary> <builds> <more, with commas> list
//   <project> <temporary> <builds> <more, with commas> move|clean|back <kind>:<name> [<step> <what happens there>]
#include "platform/files.h"
#include "storage/folders.h"
#include "storage/tree.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <json.hpp>
#include <ranges>
#ifdef _WIN32
#include <windows.h>
#endif

using namespace next;

namespace {

constexpr std::array kKinds = {"folder", "moved", "interrupted", "old", "rest", "cache", "shared"};
constexpr std::array kSteps = {"look", "copy", "compare", "aside", "link", "check", "delete"};

/// Until this program ends.
void HoldOpen(const std::filesystem::path& file) {
#ifdef _WIN32
    CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
#else
    static_cast<void>(std::fopen(file.c_str(), "rb"));
#endif
}

/// "stop", "end", "lock <file>", "write <file>", "make <folder>", "swap <folder>;<target>".
void Happen(const std::string& what, StorageWork& work) {
    const size_t space = what.find(' ');
    const std::string deed = what.substr(0, space), name = space == std::string::npos ? "" : what.substr(space + 1);
    if (deed == "stop") work.copy.isStopped = true;
    if (deed == "end") std::_Exit(7);
    if (deed == "lock") HoldOpen(PathFrom(name));
    if (deed == "write") WriteWhole(PathFrom(name), "written meanwhile");
    if (deed == "make") std::filesystem::create_directories(PathFrom(name) / "inside");
    if (deed == "swap") {
        const std::filesystem::path folder = PathFrom(name.substr(0, name.find(';')));
        std::filesystem::rename(folder, std::filesystem::path(folder) += "-away");
        MakeJunction(folder, PathFrom(name.substr(name.find(';') + 1)));
    }
}

} // namespace

int main() {
    const auto words = nlohmann::json::parse(std::cin).get<std::vector<std::string>>();
    const auto text = [&](size_t i) { return i < words.size() ? words[i] : std::string(); };
    StorageScope scope{PathFrom(text(0)), PathFrom(text(1)), PathFrom(text(2)), {}};
    const std::string more = text(3);
    for (const auto part : more | std::views::split(',')) scope.more.emplace_back(part.begin(), part.end());
    StorageWork work;
    std::vector<StorageRow> rows = FindStorage(scope, work.copy.isStopped);
    nlohmann::json said = nlohmann::json::array();
    if (text(4) == "list") {
        for (StorageRow& row : rows) {
            LookAtStorage(scope, row, work.copy.isStopped);
            said.push_back({{"kind", kKinds[static_cast<size_t>(row.kind)]}, {"name", row.name}, {"place", PathText(row.place)}, {"files", PathText(row.files)}, {"bytes", row.size.bytes},
                            {"count", row.size.files}, {"newest", row.size.newest}, {"noMove", row.noMove}, {"noClean", row.noClean}, {"noBack", row.noBack}});
        }
    } else {
        const auto row = std::ranges::find_if(rows, [&](const StorageRow& each) { return kKinds[static_cast<size_t>(each.kind)] + (":" + each.name) == text(5); });
        if (row == rows.end()) return 3;
        nlohmann::json steps = nlohmann::json::array();
        work.onStep = [&](StorageStep step) {
            const std::string name = kSteps[static_cast<size_t>(step)];
            steps.push_back(name);
            for (size_t i = 6; i + 1 < words.size(); i += 2)
                if (name == text(i)) Happen(text(i + 1), work);
        };
        const StorageResult result = text(4) == "move" ? MoveStorage(scope, *row, work) : text(4) == "clean" ? CleanStorage(scope, *row, work) : PutStorageBack(scope, *row);
        said = {{"done", result.isDone}, {"problem", result.problem}, {"steps", steps}, {"copied", work.copy.bytes.load()}, {"deleted", work.deleted.load()}};
    }
    std::puts(said.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace).c_str());
}
