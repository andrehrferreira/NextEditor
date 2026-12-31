#pragma once
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace next {

class App;

/// The editor in use runs from <folder>/app/current, and a build goes to <folder>/zig-out/bin, so that they never touch the
/// same files. nextupdate.exe changes one for the other. See docs/specs/update-and-reopen.md.
inline constexpr const char* kAppFolder = "app";
inline constexpr const char* kCurrentFolder = "current";
/// In the folder of what the editor remembers: a file for each window, named by its process, with the folder that is open.
inline constexpr const char* kWindowsFolder = "windows";

/// A window without a folder has a number, so that each one has a session of its own. The argument that opens it is "--empty" for
/// the first one and "--empty=2" for the second.
std::string EmptyArgument(int number);
/// The number in such an argument, 0 when it is another text.
int EmptyNumber(std::string_view argument);

/// Folder that holds current/ with this program. Empty when it is not the installed editor, but a build or a check.
std::filesystem::path AppFolder();
/// Opens the installed editor in the place of a build that a person started from zig-out/bin, whose files the next build has to
/// write. Returns if it did, and then this one ends. False when this is not such a build, or nothing is installed.
bool OpenInstalled(const std::vector<std::string>& arguments);
/// The Explorer starts a program in the folder of the program. The updater and all that this editor starts would be in it too,
/// and Windows does not move a folder that a program is in. So the installed editor goes to the folder that holds app/.
void LeaveCurrentFolder();

/// Says, while it exists, what this window has open. The updater reads it to open every window again, and so does the next window
/// that a person opens, for the ones that ended without closing: killed, or with the computer.
class WindowEntry {
public:
    /// How this window starts.
    struct Start {
        /// A person opened it, so every window that was cut off comes back with it. Not so for one that comes back itself.
        bool isOfPerson = false;
        /// Nobody asked for a folder, so a window that was cut off goes before the one of the last time. When a window is open
        /// already, this is a new one without a folder.
        bool isAnyFolder = false;
        /// No other window may have this folder open, because the two would write over the session of each other.
        bool isOnly = false;
        /// Of a window without a folder. When an open window has it, this one gets another and is new.
        int number = 1;
        /// Without a folder: the first number that no window has, and nothing of the last window with it but the text that was not saved.
        bool isNew = false;
        /// In a check nobody sees the windows.
        bool isHidden = false;
        /// Arguments that the windows that come back get too.
        std::vector<std::string> carried;
    };

    explicit WindowEntry(std::filesystem::path store) : m_store(std::move(store)) {}
    ~WindowEntry();
    WindowEntry(const WindowEntry&) = delete;
    WindowEntry& operator=(const WindowEntry&) = delete;

    /// Takes the folder for this window, or another one when any will do. Returns false when a window has it already, which is
    /// in front then. Waits until the windows that come back are on the screen, so that this one opens over them.
    bool Take(std::filesystem::path& folder, const Start& start);
    /// The last window of this folder ended without closing, so its agents go on with their work.
    bool WasCutOff() const { return m_wasCutOff; }
    /// Of a window without a folder.
    int Number() const { return m_number; }
    bool IsNew() const { return m_isNew; }
    /// What opens this window again: its folder, "" for the first window without one, or "--empty=2". It is the text of the entry.
    const std::string& Opened() const { return m_opened; }
    /// Windows ends the session, and not the person this window: it comes back the next time.
    void Keep() { m_isKept = true; }

private:
    std::filesystem::path m_store;
    std::filesystem::path m_file;
    std::string m_opened;
    int m_number = 1;
    bool m_isNew = false;
    bool m_wasCutOff = false;
    bool m_isKept = false;
};

/// Forgets a window that crashed and that the person does not want again, so that it does not come back with the next one.
void ForgetWindow(const std::filesystem::path& store, unsigned long process);
/// Brings the window of this process to the front. False when nobody can see it, or Windows does not let it come.
bool ShowOwnWindow();
/// Process of the window that the person is using, 0 when there is none or the system does not say it.
unsigned long ProcessInFront();

/// Looks for a newer build of this computer, and restarts the editor into it.
class Updates {
public:
    /// `store` is the folder of what the editor remembers, `carried` the arguments that every window of it gets, and `opened` what
    /// opens this one again.
    void Open(const std::filesystem::path& store, std::vector<std::string> carried, std::string opened);
    /// Looks at the folder of the builds now and then. Call once per frame.
    void Update(double now);
    /// A build that is not the one in use.
    bool HasNew() const { return !m_build.empty(); }
    /// Closes this window and opens it again, with the new build when there is one. Everything that is open comes back.
    void Restart(App& app) { RestartInto(app, {.build = m_build}); }
    /// Where the next program comes from. Without any, the same one opens again.
    struct Source {
        std::filesystem::path build = {};
        /// The MSI of a release, for an editor that Windows Installer put there.
        std::filesystem::path installer = {};
        /// With an installer: a folder outside of the editor, for the updater and for a copy of the editor of now.
        std::filesystem::path keep = {};
    };
    void RestartInto(App& app, const Source& source);
    const std::vector<std::string>& Carried() const { return m_carried; }

private:
    std::filesystem::path m_store;
    std::vector<std::string> m_carried;
    std::string m_opened;
    /// Folder of the new build, empty when there is none.
    std::filesystem::path m_build;
    double m_nextLook = 0;
};

/// Tells the updater that started this window that it opened. `name` came with --ready.
void SayReady(const std::string& name);

} // namespace next
