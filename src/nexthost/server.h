#pragma once
#include "nexthost/part.h"
#include "nexthost/roles.h"
#include "nexthost/windows.h"
#include "remote/channel.h"
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace next {

/// The host: it takes the requests, knows the windows and runs the parts, all on one thread. See docs/specs/nexthost.md.
class HostServer : public HostBase {
public:
    struct Options {
        /// Folder of what the editor remembers.
        std::filesystem::path store;
        /// The program whose windows it serves.
        std::filesystem::path editor;
        /// The host ends with this process, 0 for none. Only a check has one.
        unsigned long owner = 0;
        bool isHidden = false;
        /// Seconds that it stays when nothing needs it.
        double idle = 60;
        /// Values given with --set.
        std::vector<std::string> forced = {};
        /// Key of the registry where a check wants the start with Windows. Without one a check changes nothing of Windows.
        std::wstring signIn = {};
        /// Stands for Claude Code in a check.
        std::filesystem::path claude = {};
        /// A script in Python that stands for gh in a check.
        std::filesystem::path forge = {};
        /// Stand for the network of a team in a check.
        TeamPrograms team = {};
        /// Stands for the voice of the assistant in a check.
        VoicePrograms voice = {};
    };

    HostServer(Options options, std::string build);
    ~HostServer() override;

    /// Runs until nothing needs it. Returns false when another host has the pipe.
    bool Run();

    // ─── What the parts use ──────────────────────────────────────────────
    void Publish(HostEvent event) override;
    const std::vector<HostWindow>& Windows() const override { return m_windows.All(); }
    void AskWindow(unsigned long process, std::string method, Json parameters, std::function<void(Json answer, std::string problem)> reply) override;
    void Trust(unsigned long process, HostRole role) override { m_roles.Trust(process, role); }
    std::filesystem::path Store(std::string_view part) const override { return m_folder / part; }
    std::filesystem::path Editor() const override { return m_options.editor; }
    std::vector<std::string> EditorArguments() const override;
    bool IsHidden() const override { return m_options.isHidden; }
    std::filesystem::path Claude() const override;
    ForgePrograms Forge() const override;
    TeamPrograms Team() const override;
    VoicePrograms Voice() const override;
    bool IsScreenTaken() const override;
    double Setting(std::string_view name) const override;
    std::string SettingText(std::string_view name) const override;
    void Log(LogLevel level, std::string_view part, const std::string& text) override;
    void Wake() override;

private:
    struct Part {
        const char* name;
        std::unique_ptr<HostPart> part;
        std::string problem;
    };
    struct Pending;

    /// The operations of the base, in base_operations.cpp.
    std::vector<HostOperation> Operations();
    Json Status() const;
    std::optional<Json> Events(HostCall& call) const;

    void OpenParts();
    /// Does something in a part. A mistake there is written in the log, and the host goes on.
    template <typename Work>
    void InPart(Part& part, Work work);
    void Begin(const std::shared_ptr<RemoteRequest>& request);
    /// Returns true when it has its answer.
    bool Advance(Pending& pending);
    void Turn();
    void TakeReplies();
    /// Gives the events that are new to the parts.
    void Deliver();
    /// Sleeps until something happens, or a second passes.
    void Rest();
    bool IsNeeded() const;
    /// A newer build waits for its place, and nothing that cannot be asked again is being done.
    bool CanLeave() const;
    /// Keeps what Windows starts when the person signs in as the settings say.
    void FollowSignIn();

    void Read();
    void Write();

    Options m_options;
    std::string m_build;
    /// host/ in the store.
    std::filesystem::path m_folder;
    void* m_wake = nullptr;
    void* m_owner = nullptr;
    RemoteChannel m_channel;
    RoleBook m_roles;
    HostWindows m_windows;
    std::vector<Part> m_parts;
    std::vector<HostOperation> m_operations;
    std::vector<std::unique_ptr<Pending>> m_pending;
    std::vector<std::shared_ptr<RemoteRequest>> m_leaving;

    /// The events of the last hour, the oldest first.
    std::deque<HostEvent> m_events;
    long long m_lastEvent = 0;
    /// The last one that the parts have.
    long long m_delivered = 0;
    /// Something changed that the file does not have.
    bool m_hasChanged = false;
    double m_written = 0;
    double m_neededAt = 0;
    /// When a window asked this build to leave its place, 0 when none did.
    double m_leavesSince = 0;
    /// Of the settings, when FollowSignIn last looked.
    int m_settingsVersion = -1;
    /// What the parts said then.
    bool m_staysForPart = false;

    std::mutex m_mutex;
    /// Answers of windows, for the thread of the host.
    std::vector<std::function<void()>> m_replies;
};

} // namespace next
