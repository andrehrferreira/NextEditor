#pragma once
#include "nexthost/team/records.h"
#include "nexthost/team/rules.h"
#include <map>
#include <memory>
#include <mutex>
#include <thread>

namespace next::team {

/// Looks at the files of one shared project on a thread of its own, and says which assets have another content, are new or are gone. It reads
/// names, sizes and times only: the content is hashed by the connection program, for which the thread of the host carries the orders.
///
/// A file counts when nobody changed it for a while and no program has it open for writing. What is gone was not deleted by that, and when the
/// folder itself is away nothing is said. It writes nothing in the folder.
class Look {
public:
    struct Given {
        std::filesystem::path folder;
        /// The kinds that run by themselves and are allowed here.
        std::set<std::string> kinds;
        /// The rules of a project that shares some parts of its folder. Null when .gitignore says what is an asset.
        std::shared_ptr<const AssetRules> rules;
        /// Where it keeps the size, time and id of each file, so that the next start hashes only what is another one.
        std::filesystem::path file;
        /// The assets that are in the folder as far as the state knows. What of it is gone is said after the first look.
        std::vector<std::string> here;
        double rest = 10;
        /// Any thread calls it: there is something to take.
        std::function<void()> wake;
    };
    struct Seen {
        std::string path;
        /// Empty when no file is there any more.
        std::string id = {};
        uint64_t size = 0;
        int64_t time = 0;
        /// When the folder said so, by SteadySeconds. 0 when nobody knows: it was so at the first look.
        double at = 0;
        /// No file was there before.
        bool isNew = false;
    };

    explicit Look(Given given);
    ~Look();
    Look(const Look&) = delete;
    Look& operator=(const Look&) = delete;

    std::vector<Seen> Take(size_t most);
    /// So many seconds nobody may have touched a file before it is looked at.
    double Rest() const { return m_given.rest; }
    /// Paths for the order `hash`. Each comes back through TakeHash, or through HasFallen when the program fell.
    std::vector<std::string> ToHash(size_t most);
    /// How many are on their way.
    size_t Hashing() const;
    /// What the program says of a path, without an id when it could not read it. False when it was not asked from here.
    bool TakeHash(const std::string& path, const std::string& id);
    void HasFallen();
    /// The host put a file there itself, and the state has it. So it is missed when it goes before it was looked at.
    void IsPut(std::string path);
    /// Null until .gitignore was read.
    std::shared_ptr<const AssetRules> Rules() const;
    /// For the page: what it does now, how many assets it knows, and what it does not look at.
    Json About() const;

private:
    struct File {
        uint64_t size = 0;
        /// As Windows counts it, and 0 when only the state said that it is here.
        uint64_t time = 0;
        std::string id = {};
        size_t look = 0;
    };
    struct Touch {
        double first = 0, last = 0;
        /// It came or went, and not only its content changed.
        bool isOther = false;
    };
    struct Ask {
        std::string path;
        uint64_t size = 0, time = 0;
        double at = 0;
    };
    enum class Is { kGone, kFile, kFolder, kLink, kUnknown };
    struct About_ {
        bool isBusy = true;
        size_t files = 0, refused = 0;
        std::string why, problem;
    };
    struct Watch;

    void Run();
    bool Begin();
    /// Waits so many seconds for the folder or the host, and notes what was touched.
    void Listen(double seconds);
    void ReadRules();
    void LookAll();
    void Visit(const std::string& folder, AssetRules::Named named, double at);
    void TakePut();
    void LookAtTouched();
    void LookAtFile(const std::string& path, uint64_t size, uint64_t time, double at);
    void TakeHashes();
    /// The folder is still the one that is watched. Without it, all that is missing says nothing.
    bool IsThere();
    void TellGone(const std::vector<std::string>& paths, double at);
    void Say(Seen seen);
    void Touched(const std::string& path, double last, bool isOther);
    Is Find(const std::string& path, uint64_t& size, uint64_t& time) const;
    bool MayOffer(const std::string& path);
    AssetRules::Named NamedOf(const std::string& folder) const;
    std::filesystem::path Full(const std::string& path) const { return path.empty() ? m_given.folder : m_given.folder / PathFromText(path); }
    static std::filesystem::path PathFromText(const std::string& path);
    void Load();
    void Keep();
    void SetAbout();

    const Given m_given;
    std::unique_ptr<Watch> m_watch;

    // Only its own thread has these
    std::map<std::string, File> m_known;
    std::map<std::string, Touch> m_touched;
    std::map<std::string, Ask> m_waits; // by the path that the program got
    std::vector<std::string> m_unread;  // folders that Windows did not show
    std::map<std::string, std::string> m_refused; // the path and why it is not told
    std::shared_ptr<const AssetRules> m_rules;
    About_ m_about;
    size_t m_looks = 0;
    [[maybe_unused]] bool m_isFirst = true, m_looksAgain = true, m_hasMissed = false, m_isUnkept = false;
    [[maybe_unused]] double m_againAt = 0, m_touchedAt = 0, m_keptAt = 0, m_keepTook = 0;

    mutable std::mutex m_lock; // for all that follows
    bool m_isOver = false;
    std::vector<std::string> m_toHash;
    std::set<std::string> m_hashing;
    std::vector<std::pair<std::string, std::string>> m_hashed;
    std::vector<Seen> m_seen;
    std::vector<std::string> m_put;
    std::shared_ptr<const AssetRules> m_shownRules;
    About_ m_shown;

    std::thread m_thread; // last, as it uses all of them
};

} // namespace next::team
