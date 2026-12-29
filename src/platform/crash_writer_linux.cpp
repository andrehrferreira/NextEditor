#include "platform/crash_codes.h"
#include "platform/crash_report.h"
#include "platform/files.h"
#include "platform/places.h"
#include "platform/process.h"
#include "platform/reports.h"
#include "platform/secrets.h"
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <cxxabi.h>
#include <deque>
#include <elf.h>
#include <format>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr std::size_t kShownLines = 40;

/// The process that broke, stopped in its handler and waiting for the report.
struct Broken {
    int processId = 0, signal = 0, code = 0, quiet = 0, uncaught = 0;
    unsigned long long address = 0;
    /// r, w or x for what was done with the memory, s for a stack that ran out.
    char access = 'r';
    std::vector<std::pair<unsigned long long, int>> calls;

    bool Open(const std::string& request) {
        std::istringstream text(request);
        text >> processId >> signal >> code >> address >> access >> quiet >> uncaught;
        if (!text || processId <= 1) return false;
        unsigned long long call = 0;
        int repeated = 0;
        for (char colon = 0, comma = 0; text >> call >> colon >> repeated >> comma;) calls.emplace_back(call, repeated);
        return true;
    }
};

std::string WhatHappened(const Broken& broken) {
    switch (broken.signal) {
    case SIGSEGV:
    case SIGBUS:
        if (broken.access == 's') return "A function called itself without end (stack overflow)";
        return std::format("{} memory that is not there, at address 0x{:X} (access violation)", broken.access == 'w' ? "Wrote to" : broken.access == 'x' ? "Ran" : "Read", broken.address);
    case SIGFPE: return broken.code == FPE_INTDIV ? "Division by zero" : "Arithmetic that cannot be done";
    case SIGILL: return "Code that should never run was reached (illegal instruction)";
    case SIGABRT: return broken.uncaught ? "C++ exception that nobody caught, its message is at the end of the log" : "The program gave up (abort)";
    default: return std::format("Signal {}", broken.signal);
    }
}

/// A part of the program or of a library in the memory of the broken process.
struct Mapping {
    unsigned long long start = 0, end = 0, offset = 0;
    std::string file;
};

std::vector<Mapping> MappingsOf(int process) {
    std::vector<Mapping> mappings;
    std::ifstream maps(std::format("/proc/{}/maps", process));
    for (std::string line; std::getline(maps, line);) {
        Mapping each;
        int name = 0;
        if (std::sscanf(line.c_str(), "%llx-%llx %*s %llx %*s %*s %n", &each.start, &each.end, &each.offset, &name) < 3) continue;
        if (name > 0 && static_cast<size_t>(name) < line.size()) each.file = line.substr(static_cast<size_t>(name));
        mappings.push_back(std::move(each));
    }
    return mappings;
}

/// What the file of a program or of a library says about where its functions are.
class Module {
public:
    explicit Module(const fs::path& file) : m_bytes(ReadFile(file)) {}

    /// The address as the file counts it, from a place in the file. The place itself when the file cannot be read.
    unsigned long long AddressOf(unsigned long long place) const {
        Elf64_Ehdr header{};
        if (!Take(0, header) || std::string_view(m_bytes).substr(0, 4) != ELFMAG) return place;
        for (unsigned i = 0; i < header.e_phnum; ++i) {
            Elf64_Phdr part{};
            if (Take(header.e_phoff + i * sizeof part, part) && part.p_type == PT_LOAD && place >= part.p_offset && place < part.p_offset + part.p_filesz) return place - part.p_offset + part.p_vaddr;
        }
        return place;
    }

    /// The name of the function that has this address, empty when the file says none. All functions, and not only those that
    /// others can call, which is all that dladdr knows.
    std::string NameAt(unsigned long long address) const {
        Elf64_Ehdr header{};
        if (!Take(0, header) || std::string_view(m_bytes).substr(0, 4) != ELFMAG) return "";
        for (const unsigned wanted : {SHT_SYMTAB, SHT_DYNSYM}) {
            for (unsigned i = 0; i < header.e_shnum; ++i) {
                Elf64_Shdr table{}, words{};
                if (!Take(header.e_shoff + i * sizeof table, table) || table.sh_type != wanted || !Take(header.e_shoff + table.sh_link * sizeof words, words)) continue;
                for (unsigned long long at = 0; at + sizeof(Elf64_Sym) <= table.sh_size; at += sizeof(Elf64_Sym)) {
                    Elf64_Sym symbol{};
                    if (!Take(table.sh_offset + at, symbol) || ELF64_ST_TYPE(symbol.st_info) != STT_FUNC || address < symbol.st_value || address >= symbol.st_value + symbol.st_size) continue;
                    const unsigned long long from = words.sh_offset + symbol.st_name;
                    return from < m_bytes.size() ? std::string(m_bytes.c_str() + from) : std::string();
                }
            }
        }
        return "";
    }

private:
    template <typename T>
    bool Take(unsigned long long at, T& into) const {
        if (at > m_bytes.size() || m_bytes.size() - at < sizeof into) return false;
        std::memcpy(&into, m_bytes.data() + at, sizeof into);
        return true;
    }

    std::string m_bytes;
};

/// "next::CodeEditor::Draw" from "void next::CodeEditor::Draw<int>(int) const", as the report of Windows writes it.
std::string Readable(const std::string& symbol) {
    int failed = 0;
    const std::unique_ptr<char, void (*)(void*)> plain(abi::__cxa_demangle(symbol.c_str(), nullptr, nullptr, &failed), std::free);
    std::string name = failed == 0 && plain ? plain.get() : symbol;
    for (const std::string_view hidden : {"(anonymous namespace)::"})
        for (size_t at = 0; (at = name.find(hidden)) != std::string::npos;) name.erase(at, hidden.size());
    size_t from = 0, to = name.size();
    int depth = 0;
    for (size_t i = 0; i < name.size(); ++i) {
        if (name.compare(i, 8, "operator") == 0) break;
        if (name[i] == '<') ++depth;
        else if (name[i] == '>') --depth;
        else if (depth == 0 && name[i] == ' ') from = i + 1;
        else if (depth == 0 && name[i] == '(') {
            to = i;
            break;
        }
    }
    return name.substr(from, to - from);
}

/// "next::CodeEditor::Draw  (nexteditor + 0x1A2B)", or the module and the address in it when there is no name.
std::vector<std::string> ReadStack(const Broken& broken) {
    const std::vector<Mapping> mappings = MappingsOf(broken.processId);
    std::map<std::string, Module> modules;
    std::vector<std::string> stack;
    for (const auto& [address, repeated] : broken.calls) {
        std::string line = std::format("0x{:X}", address);
        for (const Mapping& each : mappings) {
            if (address < each.start || address >= each.end || !each.file.starts_with('/')) continue;
            const Module& module = modules.try_emplace(each.file, PathFrom(each.file)).first->second;
            const unsigned long long inside = module.AddressOf(address - each.start + each.offset);
            const std::string file = PathText(PathFrom(each.file).filename()), symbol = module.NameAt(inside);
            line = symbol.empty() ? std::format("{} + 0x{:X}", file, inside) : std::format("{}  ({} + 0x{:X})", Readable(symbol), file, inside);
            break;
        }
        if (repeated > 0) line += std::format("  and {} times more", repeated);
        stack.push_back(std::move(line));
    }
    return stack;
}

/// The first function of the editor itself, because the libraries only show where the mistake was noticed.
std::string WhereItBroke(const std::vector<std::string>& stack) {
    for (const std::string& name : stack)
        if (name.starts_with("next::") && !name.contains("ReportException") && !name.contains("ReportCrash")) return name;
    return stack.empty() ? "unknown" : stack.front();
}

std::deque<std::string> EndOf(const fs::path& log) {
    std::deque<std::string> lines;
    std::ifstream file(log);
    for (std::string line; std::getline(file, line);) {
        lines.push_back(std::move(line));
        if (lines.size() > kShownLines) lines.pop_front();
    }
    return lines;
}

void WriteText(const fs::path& path, const std::string& when, const std::string& what, const std::string& where, const std::vector<std::string>& stack, const fs::path& log) {
    std::ofstream file(path);
    file << "NextEditor, crash report\n\n" << kWhat << what << '\n' << kWhere << where << '\n' << "When:    " << when << "\n\nCalls, from the last one to the first\n";
    for (std::size_t i = 0; i < stack.size(); ++i) file << std::format("  {:>2}  {}\n", i, stack[i]);
    file << "\nEnd of the log (all of it is in editor.log)\n";
    for (const std::string& line : EndOf(log)) file << "  " << HideSecrets(line) << '\n';
}

/// Returns false when the person does not want it, or when there is nothing to ask with: it stays closed then.
bool OfferToOpenAgain(const fs::path& folder, const std::string& where, const fs::path& opened, std::vector<std::string> arguments) {
    const std::string text = "The editor closed because of an error in\n" + where + "\n\nThe report and the log are in\n" + PathText(folder) + "\n\nOpen the editor again?";
    const fs::path zenity = FindInPath("zenity");
    if (zenity.empty()) return false;
    const ProgramResult answer = RunProgram(zenity, {"--question", "--title=NextEditor", "--icon-name=dialog-error", "--no-markup", "--width=480", "--text=" + text}, {});
    if (!answer.started || answer.code != 0) return false;
    arguments.insert(arguments.end(), {"--after-crash", PathText(folder)});
    if (!opened.empty()) arguments.push_back(PathText(opened));
    OpenProgram(OwnProgram(), arguments);
    return true;
}

} // namespace

int WriteCrashReport(const std::string& request, const fs::path& log, const fs::path& opened, const std::vector<std::string>& carried) {
    Broken broken;
    if (!broken.Open(request)) return EXIT_FAILURE;
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    const std::string day = std::format("{:04}-{:02}-{:02}", local.tm_year + 1900, local.tm_mon + 1, local.tm_mday);
    const fs::path folder = log.parent_path().parent_path() / "crashes" / std::format("{}_{:02}-{:02}-{:02}_{}", day, local.tm_hour, local.tm_min, local.tm_sec, broken.processId);
    std::error_code problem;
    fs::create_directories(folder, problem);
    fs::permissions(folder, fs::perms::owner_all, problem); // the log is only for the person

    const std::vector<std::string> stack = ReadStack(broken);
    const std::string where = WhereItBroke(stack);
    WriteText(folder / "crash.txt", std::format("{} {:02}:{:02}:{:02}", day, local.tm_hour, local.tm_min, local.tm_sec), WhatHappened(broken), where, stack, log);
    CopyLog(folder, log);
    kill(broken.processId, SIGKILL); // its frozen window goes away before the question
    KeepNewestReports(log.parent_path().parent_path());
    return broken.quiet || OfferToOpenAgain(folder, where, opened, carried) ? EXIT_SUCCESS : kStaysClosed;
}

int WriteHangReport(const std::string&, const fs::path&) { return EXIT_FAILURE; }

} // namespace next
