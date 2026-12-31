#pragma once
#include "platform/kept_process.h"
#include "terminal/pseudo_console.h"
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace next {

/// The console of a shell in the panel: one that ends with the window, or one that a keeper has and that goes on without it.
class ShellConsole {
public:
    /// What runs in it.
    struct Program {
        std::filesystem::path file;
        std::vector<std::string> arguments;
        std::filesystem::path folder;
    };

    /// Returns what went wrong, empty when nothing did. With a place it goes in a keeper there, and what goes wrong with that comes later,
    /// in Refusal.
    std::string Start(const std::optional<KeeperPlace>& place, Program program, int columns, int rows);
    /// Takes the one of this keeper. Returns false when that keeper is gone.
    bool Attach(const std::string& keeper);
    /// Why there is no program in the keeper: it was refused, or the keeper that was attached is gone. Empty when nothing is wrong.
    std::string Refusal() const;
    /// Starts the program that a keeper refused without one, with what was typed meanwhile. Returns as Start.
    std::string StartWithout();

    bool Write(std::string_view text);
    std::string Read() { return m_kept ? m_kept->Read() : m_own.Read(); }
    void Resize(int columns, int rows);
    bool IsRunning() const { return m_kept ? m_kept->IsRunning() : m_own.IsRunning(); }
    unsigned long ExitCode() const { return m_kept ? m_kept->ExitCode() : m_own.ExitCode(); }
    std::filesystem::path Folder(bool ofChild) { return m_kept ? m_kept->Folder(ofChild) : m_own.Folder(ofChild); }

    /// The one of the keeper, null when there is none.
    KeptTerminal* Kept() { return m_kept ? &*m_kept : nullptr; }
    /// The name of the keeper, empty when there is none.
    std::string Keeper() const { return m_kept ? m_kept->Keeper() : ""; }

private:
    PseudoConsole m_own;
    std::optional<KeptTerminal> m_kept;
    /// Why the keeper was not even started.
    std::string m_problem;
    // For a program that the keeper refuses.
    Program m_program;
    int m_columns = 0;
    int m_rows = 0;
    std::string m_typed;
};

} // namespace next
