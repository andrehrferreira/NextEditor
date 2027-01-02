#pragma once
#include "platform/json_text.h"
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace next::lend {

/// The 3D script that the person of this PC named. The other kinds are `<service>:<kind of work>`, such as "openai:image".
inline constexpr const char* kScript = "3d-script";
/// The most of a day and of a week for a service, whose units differ a lot: one thing or many tokens.
inline constexpr double kMostOfService = 1e9;
inline bool IsOfService(std::string_view kind) { return kind != kScript; }
/// Requests of one person that wait or run at once, the script and the services apart: a long queue of the card keeps no question
/// waiting. Those that ended wait only until the other PC took the result.
inline constexpr size_t kMostOpen = 4;

/// Minutes of the graphics card, or the things, tokens or decisions of a service.
struct Minutes {
    double day = 0, week = 0;
};

/// Which requests are meant.
enum class Lent { Script, Services };
inline Lent GroupOf(std::string_view kind) { return IsOfService(kind) ? Lent::Services : Lent::Script; }

/// What the others of the team may use of this PC, what they used, and what they use now. All of it is on the disk before a run begins.
/// It knows no network and no clock. See docs/specs/team-network.md, "Hardware of others".
class Uses {
public:
    /// A request from the ask until its result is gone. Until it ends it counts with the most that it can take.
    struct Open {
        std::string id, person, name, pc, kind;
        double most = 0;
        /// When it was asked for, and when it came on the card, 0 before.
        int64_t asked = 0, began = 0;
        /// Its minutes on the card, once it ended. They count from then on.
        std::optional<double> spent = {};
        /// What the lender needs to go on with it after a fall. It goes with the request.
        Json more = Json::object();
    };
    /// What stays of a request: never what was asked for, nor what was made.
    struct Line {
        int64_t time = 0;
        std::string id, person, name, pc, kind;
        double minutes = 0;
        /// "made", "failed", "by-time", "stopped", "given-up", "refused", "taken-out" or "cut-off".
        std::string end;
        /// Numbers and the model, from the member `line` of `more` of the request.
        Json more = Json::object();
    };

    // What these give as text is what went wrong, empty when nothing did.
    std::string Read(const std::filesystem::path& folder, int64_t now);

    Minutes LimitOf(const std::string& person, const std::string& kind) const;
    /// `most` is what one run can take, 1 for a service. Without minutes the right is taken away.
    std::string SetLimit(const std::string& person, const std::string& kind, Minutes limit, double most);
    /// Takes every right of a person who is not in the team any more.
    std::string Forget(const std::string& person);
    /// The persons with a right.
    std::vector<std::string> People() const;
    bool IsOnlyAway() const { return m_isOnlyAway; }
    std::string SetOnlyAway(bool isOnlyAway);

    /// With all PCs of the person together, and with the most of what did not end yet.
    Minutes Used(const std::string& person, const std::string& kind, int64_t now) const;
    /// Why this person gets no run of so many minutes now, in a sentence for them.
    std::string WhyNot(const std::string& person, const std::string& kind, double most, int64_t now) const;
    /// Why a request that is there may not come on the card any more: the limit can be another one since it was asked for.
    std::string WhyNotOnCard(const std::string& id, int64_t now) const;
    /// Counts it from now on. When it cannot be written it does not count, and may not begin.
    std::string Take(Open open);
    /// It comes on the card now. It looks at the limit again.
    std::string Begin(const std::string& id, int64_t now);
    /// Keeps `more` of it.
    std::string Keep(const std::string& id, Json more);
    /// It ended after so many minutes on the card, and stays with `more` until it is closed.
    std::string End(const std::string& id, double minutes, Json more);
    /// Nobody needs it any more: its line is written, and it goes. The minutes are those of End when it ended before. While the line
    /// cannot be written it stays.
    std::string Close(const std::string& id, double minutes, const std::string& end);
    const Open* Find(std::string_view id) const;
    /// A request with this id ended, in this month or the one before.
    bool HasLine(std::string_view id) const;
    /// In the order in which they were asked for.
    const std::vector<Open>& All() const { return m_open; }

    /// The newest first. Only of this person, or of all when it is empty.
    std::vector<Line> Newest(size_t most, const std::string& person, Lent group) const;
    /// What each person used of each kind, without what did not end yet.
    struct Sum {
        std::string person, name, kind;
        double day = 0, week = 0, month = 0;
    };
    std::vector<Sum> Sums(int64_t now, Lent group) const;

private:
    /// What of it counts at which time: at the moment it came on the card.
    static Line LineOf(const Open& open, double minutes, const std::string& end);
    std::filesystem::path MonthOf(int64_t time) const;
    /// Takes away the months that are too old.
    void Tidy(int64_t now) const;
    std::string Write() const;

    std::filesystem::path m_folder;
    bool m_isOnlyAway = true;
    std::map<std::string, std::map<std::string, Minutes>> m_rights;
    std::vector<Open> m_open;
    /// Of this month and the one before, for what was used.
    std::vector<Line> m_lines;
};

Json ToJson(const Uses::Line& line);

} // namespace next::lend
