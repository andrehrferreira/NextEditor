#pragma once
#include "agent/markdown.h"
#include "agent/text_page.h"
#include "app/editor.h"
#include "platform/later.h"
#include "pulls/changes.h"
#include "pulls/forge.h"
#include "pulls/review.h"
#include <string>
#include <vector>

namespace next {

/// The list of the pull requests, in the side bar.
void DrawPulls(App& app);

/// The page of one pull request.
class PullPage : public Editor {
public:
    explicit PullPage(std::string key) : m_key(std::move(key)) {}
    const char* Kind() const override { return "Pull request"; }
    void Draw(App& app) override;
    bool CanSave() const override { return false; }
    std::string State() const override;

private:
    void DrawHead(const PullRequest& pull, bool isOpen);
    /// What Claude found in the commit, and the buttons for it. `isOpen` is while the server has it in the list.
    void DrawReview(App& app, const PullRequest& pull, bool isOpen);
    /// The comments, which only the person changes and sends.
    void DrawDraft(App& app, const PullRequest& pull, const PullReview& review);

    std::string m_key;
    /// The commit of the list for which the content was last read. The content can be of a newer one.
    std::string m_commit;
    Later<PullContent> m_reading;
    PullContent m_content;
    std::vector<MarkBlock> m_body;
    std::vector<ChangedFile> m_files;
    TextPage m_page;
    /// What is known about the review, for State.
    Json m_shown;
};

/// The page where the person chooses the repositories.
class RepositoriesPage : public Editor {
public:
    const char* Kind() const override { return "Page"; }
    void Draw(App& app) override;
    bool CanSave() const override { return false; }

private:
    Later<ForgeRepositories> m_reading;
    ForgeRepositories m_known;
    std::string m_search;
    bool m_hasAsked = false;
};

} // namespace next
