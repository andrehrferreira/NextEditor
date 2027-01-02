#pragma once
#include "platform/json_text.h"
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <vector>

/// Where the two parts of the host meet that lending needs: the one with the script and the services, and the one with the network. Both run on one thread.
namespace next::lend {

/// What the script of this PC can for somebody of the team.
struct Able {
    /// How many pictures it takes, 0 for words.
    std::vector<size_t> takes;
    /// Minutes that one run can take.
    double most = 0;
};

/// A run for somebody of the team. What it says can go to the PC of that person, so it has no path and nothing that the script said.
struct LentRun {
    enum class State {
        /// It never came on the card.
        None,
        Runs,
        Made,
        Failed,
    };
    struct File {
        std::filesystem::path path;
        /// Such as ".glb".
        std::string end;
        uint64_t size = 0;
    };
    State state = State::None;
    /// On the card until now, or until its end. All that it could take when its end is not known. Of a service: things, tokens or
    /// decisions, and while it runs the most that it can take.
    double minutes = 0;
    /// The word of Uses::Line.
    std::string end = {};
    std::string why = {};
    std::vector<File> files = {};
    /// For the history, of a service: its model, the cost as it says it, the seconds and the tokens.
    Json line = Json::object();
};

/// Runs for somebody of the team, whoever makes them. Each is known by a number that is never given twice.
class LentRuns {
public:
    virtual ~LentRuns() = default;
    virtual LentRun LookAtLent(long long number) const = 0;
    /// The runs that are wanted. Each other one is ended and deleted. Before the first call all of them stay.
    virtual void KeepLent(std::set<long long> wanted) = 0;
};

/// Makes the runs of the 3D script.
class Maker : public LentRuns {
public:
    /// Nothing while there is no script.
    virtual std::optional<Able> AbleNow() const = 0;
    /// How many are on the card or go on it before any that is lent.
    virtual size_t Ahead() const = 0;
    /// Starts it now, for at most so many minutes. Gives why it did not, empty when it did.
    virtual std::string MakeLent(long long number, const std::vector<std::filesystem::path>& pictures, const std::string& words, double most) = 0;
};

/// A kind of work of a service with a key that the person can lend.
struct Lendable {
    /// As in Uses, such as "openai:image".
    std::string kind;
    /// Of the service, and of the kind of work.
    std::string name, title;
    /// What is counted, such as "pictures", and how many of it a day begins with when the person lends it.
    std::string unit;
    double usualDay = 0;
    /// The most pictures that it takes.
    size_t takes = 0;
    bool isReady = false;
    /// Why it is not ready, in words that the other PC may have.
    std::string why = {};
};

/// Makes the runs of the services with a key. Nothing that it gives has the key, or words of a service that it did not look through.
class KeyMaker : public LentRuns {
public:
    /// Cheap: it reads no file.
    virtual std::vector<Lendable> All() const = 0;
    /// Checks the whole file of a work and gives the most that it can take, or why it is refused.
    virtual std::expected<double, std::string> MostOf(const std::string& kind, const std::string& work, size_t pictures) const = 0;
    /// Why nothing that takes so much can be made now, empty when it can: how the service is, and the limit of the person themselves.
    virtual std::string WhyNot(const std::string& kind, double most) const = 0;
    /// Starts it. Gives why it did not, empty when it did. A number that is known makes nothing new.
    virtual std::string MakeLent(long long number, const std::string& kind, const std::vector<std::filesystem::path>& pictures, const std::filesystem::path& work, double most) = 0;
};

/// Why nobody can be asked, when nobody lends. Who has no team reads this nowhere.
inline constexpr const char* kNobodyLends = "Nobody of the team lends their 3D script to you";

/// One picture that a model is made from.
struct Picture {
    /// Such as "image/png".
    std::string type;
    std::string bytes;
};

/// How something is that the team was asked for. All of its texts can go to a conversation, so what another PC said is cut and
/// cleaned before it comes here.
struct Asked {
    enum class State {
        /// Nobody knows it, or not any more.
        None,
        /// It waits, runs or comes.
        Works,
        Made,
        Failed,
    };
    State state = State::None;
    /// Such as "In the queue of STUDIO-02, 2 before it". Only for who looks, so it wakes nobody.
    std::string progress = {};
    /// The name of the PC that makes it, for a person.
    std::string pc = {};
    /// Why it failed, without a full stop.
    std::string why = {};
    /// Nothing was made of it and nothing was paid: the other PC said no to it. Each other failure may have been made there.
    bool isNotMade = false;
    /// Of a service, as the other PC said it. Empty when it did not.
    std::string model = {};
    /// When it is made: 1 or more, whole, looked at and inside of `folder`, where who takes them may write a file of its own.
    std::vector<LentRun::File> files = {};
    std::filesystem::path folder = {};
};

/// Asks the PCs of the team for runs of their scripts and for work of their services. Each has a name that who asks gives it, such as
/// "j12-1", and is known by it after the end of the host too. Nothing here waits, and LookAt is called each second for each one.
class Borrower {
public:
    virtual ~Borrower() = default;
    /// A PC that is on lends to this one. While not, WhyNotAsk is never empty.
    virtual bool IsLent() const = 0;
    /// Why no PC can make this now, such as that the limit is reached or that the one that lends is off. One sentence with the name of
    /// the PC and without a full stop, for the person and the conversation. kNobodyLends when there is nothing else to say.
    virtual std::string WhyNotAsk(size_t pictures, size_t largestPicture) const = 0;
    /// Keeps it on the disk and asks. Words or pictures, never both. Gives why it did not, empty when it did. A name that is known
    /// makes nothing new.
    virtual std::string Ask(const std::string& name, const std::vector<Picture>& pictures, const std::string& words) = 0;
    virtual Asked LookAt(const std::string& name) const = 0;
    /// The services with a key that others lend, one for each PC and kind of work: `id` is the PC, `kind` such as "openai:image", then
    /// service, serviceName, person, name, pc, isOn, isReady, why, takes, unit, day and week.
    virtual Json Services() const { return Json::array(); }
    /// Why this PC cannot make it now, in one sentence without a full stop. `most` is what it can take: things, tokens or decisions.
    virtual std::string WhyNotAskKey(const std::string& /*pc*/, const std::string& /*kind*/, double /*most*/, size_t /*pictures*/, size_t /*largestPicture*/) const { return "Nobody of the team lends this to you"; }
    /// As Ask, of one PC and with the file of WriteWork. What it asks for is made and paid once at most.
    virtual std::string AskKey(const std::string& name, const std::string& pc, const std::string& kind, double most, const std::vector<Picture>& pictures, const std::string& work) {
        static_cast<void>(name), static_cast<void>(work);
        return WhyNotAskKey(pc, kind, most, pictures.size(), 0);
    }
    /// Those that are wanted. Each other one is given up, and its files are deleted. Before the first call all of them stay.
    virtual void KeepAsked(std::set<std::string> wanted) = 0;
};

struct Desk {
    /// Null while the part with the script is not there.
    Maker* maker = nullptr;
    /// Comes and goes with it.
    KeyMaker* keys = nullptr;
    /// Null while the part with the network is not there.
    Borrower* borrower = nullptr;
};
inline Desk& TheDesk() {
    static Desk desk;
    return desk;
}

} // namespace next::lend
