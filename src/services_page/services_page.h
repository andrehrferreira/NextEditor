#pragma once
#include "app/editor.h"
#include "platform/json_text.h"
#include <memory>
#include <string>
#include <string_view>

namespace next {

inline constexpr std::string_view kServicesDocument = "AI Services";

/// The page of the AI services: their order for each kind of work, how each one is, and what is being made. All of it comes from the
/// host, which has the keys, and a key never comes here. See docs/specs/ai-services.md.
class ServicesPage : public Editor {
public:
    const char* Kind() const override { return "Page"; }
    void Draw(App& app) override;
    bool CanSave() const override { return false; }
    std::string State() const override;

private:
    /// What the host said last. The page may be closed when an answer comes.
    struct Board {
        Json now;
        bool isAsking = false;
        /// Of the last thing that the person did here.
        std::string problem;
        double nextTry = 0;
    };

    void Refresh(App& app);
    /// Tells the host what the person did. The change comes back with the next board.
    void Tell(App& app, const char* operation, Json parameters);
    void DrawKind(App& app, const Json& kind);
    void DrawService(App& app, const std::string& kind, const Json& services, size_t index);
    /// What is left of one that a colleague lends, below its line, or why it is not ready.
    void DrawLeft(const std::string& name, const Json& lent, const char* state);
    /// What the PCs of those who lend see.
    void DrawWhatTheySee();
    void DrawModel(App& app, const std::string& kind, const std::string& service, const std::string& model);
    void DrawJobs();
    /// The key of the conversations with a model of another company, which need nothing of the host.
    void DrawOpenRouter(App& app);

    std::shared_ptr<Board> m_board = std::make_shared<Board>();
    /// The model that the person types: kind and service, and the text.
    std::string m_edited, m_model;
    /// The import of keys as it was drawn last, for State.
    Json m_import;
    /// The same of the address for programs.
    Json m_programs;
    /// The same of the 3D script of the person.
    Json m_ownScript;
    /// The same of the limits for the week.
    Json m_weekLimit = Json::object();
    /// What the page says of those that others lend, by kind and name, and what their PCs see.
    Json m_lent = Json::object();
};

} // namespace next
