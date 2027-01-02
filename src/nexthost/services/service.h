#pragma once
#include "platform/web_send.h"
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/// What every AI service has to have. An adapter is one file with functions that do not touch the network: they write a request and
/// read an answer. See docs/specs/ai-services.md.
namespace next::services {

enum class Kind { Image, Model3d, Speech, Sound, Chat, Judge };

struct KindWords {
    Kind kind;
    /// In the files and the messages.
    const char* id;
    /// For the person.
    const char* title;
    /// The services in the order to begin with.
    std::vector<const char*> order;
    /// One of what it makes, and several.
    const char *one, *many;
    /// More of them than this in an hour, for one project, and the person is asked first. 0 never asks for that.
    int mostInHour = 0;
    /// What the question to the person begins with for "today up to".
    int usualToday = 10;
};
const std::vector<KindWords>& Kinds();
const KindWords& WordsOf(Kind kind);
/// What a limit of this kind counts, several of them, such as "pictures", or "tokens" for an answer.
const char* UnitOf(Kind kind);
/// The answer goes to the session, and no file is made.
constexpr bool IsAnswer(Kind kind) { return kind == Kind::Chat || kind == Kind::Judge; }

/// What somebody asked for.
struct Work {
    struct Picture {
        /// Such as "image/png".
        std::string type;
        std::string bytes;
        /// Its name at the service, when that takes pictures before the work.
        std::string handle = {};
    };
    Kind kind = Kind::Image;
    std::string prompt = {};
    /// Such as "1024x1024", empty for what the service likes.
    std::string size = {};
    /// Of the file, as FormatOfName gives it.
    std::string format = "png";
    std::vector<Picture> from = {};
    /// Who speaks, as the service names it. Empty for the usual one.
    std::string voice = {};
    /// How long a sound is, 0 for what the service likes.
    double seconds = 0;
    /// A file of the project whose text goes with a question.
    struct File {
        std::string name, text;
    };
    std::vector<File> files = {};
    /// What is decided, and the only answers there are: one of `options`, or how far it is on `levels`, which begin with the lowest.
    /// Without both it is yes or no. `prompt` is then what the questions are about.
    std::vector<std::string> questions = {}, options = {}, levels = {};
    /// A conversation that a program of the developer keeps itself, in the place of `prompt` and `files`. It goes out as it is.
    struct Message {
        /// "system", "user" or "assistant".
        std::string role, text;
    };
    std::vector<Message> messages = {};
    /// The most tokens that who asked wants back, 0 for as many as the host allows.
    int mostWritten = 0;
    /// Given by the host, by the choice of the person for this service.
    std::string model = {};
};

/// What an answer of a service means. The host does the rest, the same for all of them.
enum class Answer {
    Done,
    /// It goes on there. `handle` is its name.
    Working,
    /// The credit or the plan ended.
    Empty,
    /// The limit of the moment.
    Slow,
    /// The content or the parameters.
    Refused,
    BadKey,
    /// No answer, or one that nobody knows.
    Broken,
};

struct Outcome {
    Answer answer = Answer::Broken;
    /// For the person and for the session, in the words of the service.
    std::string reason = {};
    /// When the credit or the limit is back, or when to look again, in seconds since 1970. 0 when the service does not say.
    int64_t until = 0;
    /// Broken: something may have been made there, and paid, so it is not asked for again.
    bool mayBeMade = false;
    /// Broken: what went on there ended without a result, so there is nothing more to look at.
    bool isOver = false;
    std::string handle = {};
    /// Working: how far it is, for the person and for the session.
    std::string progress = {};
    /// Done: what the person should know of it, such as who made it.
    std::string note = {};
    /// As the service tells it, such as "30 credits".
    std::string cost = {};
    /// The same in US$, below 0 when the service does not say it.
    double dollars = -1;
    struct Result {
        std::string bytes = {};
        /// Where to get it, when the answer did not have it.
        std::string address = {};
        /// Its name from the folder of the project, when it is there already.
        std::string file = {};
    };
    std::vector<Result> results = {};
    /// The answer to a question. Of decisions: a list in JSON, one for each question.
    std::string text = {};
    /// The model that made it, when that is not the choice of the person of this PC.
    std::string model = {};
    /// Of a question, 0 when the service does not say.
    int64_t tokensIn = 0, tokensOut = 0;
    /// The answer ends at the limit of what is written.
    bool isCut = false;
};

/// What is left at a service.
struct Credit {
    /// "1200 credits".
    std::string words = {};
    double left = 0;
    bool isKeyWrong = false;
};

/// If a service that takes credit, which was bought before, asks as one that is paid by use. With false it asks only above
/// `mostInHour` of KindWords, as one that costs nothing more.
inline constexpr bool kCreditAsksFirst = true;

struct Service {
    const char* id;
    const char* name;
    /// What it is good for, also before there is an adapter for it.
    std::vector<Kind> kinds;
    /// What the adapter below can do.
    std::vector<Kind> ready = {};
    /// "https://api.example.com/": where its key may go, and the first one is where its requests go.
    std::vector<std::string> addresses = {};
    /// The names that programs give to its key, for the import from .env files.
    std::vector<const char*> variables = {};
    /// The script of the person on this computer, with no address and no key. See own_runs.h.
    bool isOwn = false;
    /// With isOwn: the one that somebody of the team lends. See team_script.h.
    bool isOfTeam = false;
    /// With isOfTeam: the PC that lends this service with a key. See team_keys.h.
    std::string lender = {};
    /// It asks with the logins of the person at other services, and those are theirs alone: it is never lent to the team.
    bool isOfLogins = false;
    /// It works without a key too.
    bool isKeyOptional = false;
    /// The kinds that want the key also then.
    std::vector<Kind> withKey = {};
    /// The kinds whose credit is the plan of the model. Its end counts for that request alone and says nothing of the other kinds,
    /// nor theirs of it.
    std::vector<Kind> ofPlan = {};
    /// The model of each kind, until the person says another one.
    std::map<Kind, const char*> models = {};
    /// Why this model cannot be chosen, empty when it can. Null when every name is taken.
    std::string (*whyNotModel)(Kind kind, const std::string& model) = nullptr;
    /// Every request costs money, with no plan and no credit that was bought before. The person is asked before each of them.
    bool isPaidByUse = false;
    /// Every request takes from a credit that was bought before.
    bool takesCredit = false;
    /// Each answer says what it cost in US$, so the person can limit those too.
    bool tellsDollars = false;
    /// What one of these costs, in words for the person and with where it is from. Empty, or null, when that is not known.
    std::string (*price)(const Work& work) = nullptr;
    /// The most pictures that it takes to start from.
    size_t mostPictures = 0;
    WebRequest (*begin)(const Service& service, const Work& work) = nullptr;
    /// Asks how something is that goes on there. Null when the first answer is the result.
    WebRequest (*look)(const Service& service, const std::string& handle) = nullptr;
    /// Sends a picture before the work, for a service that takes none inside of the request. The name that it gets there is the
    /// `handle` of the outcome.
    WebRequest (*upload)(const Service& service, const Work::Picture& picture) = nullptr;
    Outcome (*read)(const WebReply& reply, int64_t now) = nullptr;
    /// Asks what is left, which costs nothing. Null when the service does not tell.
    WebRequest (*balance)(const Service& service) = nullptr;
    /// Nothing when the answer does not say.
    std::optional<Credit> (*credit)(const WebReply& reply) = nullptr;

    bool Can(Kind kind) const;
    bool WantsKey(Kind kind) const;
    bool IsOfPlan(Kind kind) const;
    /// The person is asked before each request, and not only above the limit of an hour.
    bool AsksFirst() const { return isPaidByUse || (takesCredit && kCreditAsksFirst); }
};

/// One that is there never moves, because a thread can hold it while others are added at the end.
using ServiceList = std::deque<Service>;

/// All that the editor knows of, with and without an adapter.
ServiceList KnownServices();
const Service* Find(const ServiceList& services, std::string_view id);

/// The name of the key of a service, as in `{key}` of a header.
inline constexpr const char* kKeyName = "key";

} // namespace next::services
