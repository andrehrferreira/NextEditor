#pragma once
#include "agent/claude_link.h"
#include "platform/later.h"
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace next {

/// Something that a step has to hand in.
struct StepFile {
    std::string name;
    /// For people and models.
    std::string what;
};
/// A script of the project that looks at the files, before a model does.
struct StepCheck {
    std::string title;
    std::vector<std::string> run;
};
/// One step of a kind of work, as the project wrote it.
struct Step {
    std::string name;
    std::string title;
    /// File of the project, and the heading after a #.
    std::string directive;
    std::vector<std::string> after;
    std::vector<StepFile> files;
    std::vector<std::string> references;
    std::vector<StepCheck> checks;
    /// What stays shut until this step is open.
    std::vector<std::string> commands;
    std::vector<std::string> tools;
    /// The person says yes too.
    bool asksPerson = false;
};
/// The steps of a project, from .nexteditor/steps.json.
struct StepList {
    std::string works;
    std::vector<Step> steps;
    /// What is wrong with the file, empty for nothing. What could be read is there all the same, so that it stays shut.
    std::string problem;
    const Step* Find(std::string_view name) const;
};
/// Never throws.
StepList StepsFrom(const std::string& text);

/// The files that decide a check beside the list: the scripts, the references and the directives. A worker could write them too.
struct StepSources {
    /// By path. A directive has its heading in it, and only the part below that counts.
    std::map<std::string, std::string> hashes;
    /// By step.
    std::map<std::string, std::string> directives;
};
/// As they are on the disk now.
StepSources SourcesOf(const StepList& list, const std::filesystem::path& folder);

/// What one line in the directive would have prevented. It is text of a model: see WhyNoLesson.
struct StepLesson {
    std::string step, title, line, check;
    /// The fault that it came from, and the piece of work where it was mended last.
    std::string fault, work;
    /// How often the fault was mended and the step accepted.
    int count = 0;
    /// Out is one that may not go in, and Back one that the person took back: neither goes in again.
    enum class State { Counted, In, Out, Back };
    State state = State::Counted;
    /// Why it is not in the directive, for the person.
    std::string why;
    int64_t when = 0;
};

enum class StepState { None, Checking, Waits, Again, Larger, Person, Open };
/// A file as it was when it was handed in.
struct HandedFile {
    /// From the folder of the project, with /.
    std::string path;
    std::string hash;
    int64_t size = 0;
    int64_t written = 0;
};
/// How far one step of one piece of work is.
struct StepRecord {
    StepState state = StepState::None;
    /// Checks that said "again" to the worker.
    int tries = 0;
    /// "supervisor", "person", "larger" or "earned", when it is open.
    std::string by;
    std::vector<HandedFile> files;
    /// Of each try, in lines that were made ready for a model.
    std::vector<std::vector<std::string>> faults;
    /// Of the last try that was refused. It counts when the step opens. No title is none.
    StepLesson lesson;
    /// What the person said about it on the Board.
    std::string words;
    /// What the Board asks the person while the state is Person, and if a larger model found it good already.
    std::string question;
    bool isApproval = false;
    /// The conversations, by their session.
    std::string worker;
    std::string helper;
    /// Seconds since 1970, 0 when nobody said.
    int64_t until = 0;
    int64_t when = 0;
    /// Seconds that its worker worked at it. Those of the accepted ones say how long the step usually takes.
    double worked = 0;
    /// Questions to a larger model because it was stuck, and why it was, for the person. `stuckAt` is the last use of a tool that counted.
    int asked = 0;
    std::string stuck, stuckAt;
    /// The window that checks it now.
    unsigned long window = 0;
    std::string born;
};
/// One line of the numbers, see docs/specs/supervisor.md.
struct StepNumbers {
    std::string step, worker, supervisor, round, verdict, cause, directive;
    int tries = 0;
    bool isFreeGood = false, hasLesson = false;
    int64_t in = 0, out = 0;
    double cost = 0, seconds = 0;
};

/// The steps of the folder of this window and how far each piece of work is. The state is in the data of the editor and never in the
/// project, where the smaller model writes all day. Two windows can have it: each change reads the file again in its turn.
class Steps {
public:
    /// `file` and `day` are empty in a check that remembers nothing.
    void Open(std::filesystem::path folder, std::filesystem::path store, std::filesystem::path file);
    /// Reads steps.json and the state again when somebody wrote them. Looks at most once a second. Call once per frame.
    void Update(double now);

    /// The project has a file of steps, also one that nobody accepted yet or that is broken.
    bool HasList() const;
    /// The list in force: the one that the person accepted, and before that the one of the project.
    const StepList& List() const { return m_list; }
    /// The person has to look at the list or at one of its sources, because it is new or another one.
    bool MustAsk() const { return m_mark != m_acceptedMark; }
    /// Says which list the person is asked about. Empty when the project has none any more.
    const std::string& Mark() const { return m_mark; }
    /// The person accepted the list with this mark. False when it is another one by now, or when it could not be kept.
    bool Accept(const std::string& mark);
    /// The mark of this text together with its sources.
    static std::string MarkOf(const std::string& text, const StepSources& sources);
    /// The text of the directive that the person accepted, whatever the file says by now.
    std::string Directive(const std::string& step) const;
    /// The sources that are other ones than the person accepted. Empty when nothing was accepted before.
    std::vector<std::string> Changed() const;
    /// Text of the list in force.
    const std::string& Text() const { return m_accepted.empty() ? m_ofProject : m_accepted; }
    const std::filesystem::path& Folder() const { return m_folder; }
    const std::filesystem::path& Store() const { return m_store; }

    /// The piece of work of a path that a model gave, empty when it is none. Throws nothing.
    std::string WorkOf(std::string_view given) const;
    /// All pieces whose folder is named in this text.
    std::vector<std::string> WorksIn(std::string_view text) const;
    /// Null for one that nobody handed in.
    const StepRecord* Find(const std::string& work, const std::string& step) const;
    const std::map<std::string, std::map<std::string, StepRecord>>& All() const { return m_works; }
    /// Open, and none of its files changed by size or time. One that changed is hashed on another thread and is shut meanwhile.
    bool IsOpen(const std::string& work, const std::string& step);
    /// Why this may not run now, in words for a model. Empty when it may. `input` is what the tool was given, `folder` where it runs.
    std::string WhatShuts(const std::string& tool, const Json& input, const std::string& folder);

    /// Changes one record in the turn of the file. False when another window holds it: nothing was changed.
    bool Change(const std::string& work, const std::string& step, const std::function<void(StepRecord&)>& change);
    const std::vector<StepLesson>& Lessons() const { return m_lessons; }
    /// Counts the lessons of the steps that are open now, and puts one that came twice into its directive when its piece of work is
    /// done and nothing is checked. The list stays accepted. True when something was written.
    bool Learn();
    /// Takes the line of a lesson out of its directive, for ever. False when it could not be written.
    bool TakeBack(const std::string& step, const std::string& title);

    /// Takes one of the checks of today. False when there is none left, or when nobody can count.
    bool TakeCheck(int most);
    void GiveCheckBack();
    int ChecksToday() const;
    void Write(const StepNumbers& numbers) const;
    /// Where the numbers are, and the name of this project in them.
    std::filesystem::path NumbersFile() const { return m_store.empty() ? std::filesystem::path() : m_store / "steps.jsonl"; }
    std::string Project() const;

private:
    bool ChangeFile(const std::function<void(Json&)>& change);
    void ReadState(const Json& state);
    void ReadList();
    bool ChangeDirective(const std::string& step, const std::string& title, bool isIn);
    /// A check that a window left in the middle did not end, so the step may be handed in again.
    void ForgetGone();
    void TakeHashes();
    std::string WhyShut(const std::string& work, const Step& step);
    const std::vector<std::string>& Folders() const;

    std::filesystem::path m_folder, m_store, m_file;
    StepList m_list;
    /// Text of the project and of the list that is in force, and their marks: the text and its sources.
    std::string m_ofProject, m_mark, m_accepted, m_acceptedMark;
    StepSources m_sources, m_acceptedSources;
    /// What the list of the project names, to see when one is written.
    std::vector<std::string> m_sourceFiles;
    std::map<std::string, std::map<std::string, StepRecord>> m_works;
    std::vector<StepLesson> m_lessons;
    /// What a check that remembers nothing has instead of a file.
    Json m_state = Json::object();
    std::filesystem::file_time_type m_listTime{}, m_stateTime{}, m_dayTime{};
    std::vector<std::filesystem::file_time_type> m_sourceTimes;
    double m_next = 0;
    int m_checks = 0;
    std::string m_day;
    mutable std::vector<std::string> m_folders;
    mutable std::chrono::steady_clock::time_point m_foldersAt{};
    /// The files that another time or size has, hashed again on another thread.
    struct Hashed {
        std::string work, step;
        std::vector<HandedFile> files;
    };
    Later<Hashed> m_hashing;
};

/// Seconds since 1970 when this day ends here.
int64_t NextMidnight();
/// The part of a file of Markdown below this heading, until the next one of the same or a higher level.
std::string PartUnder(const std::string& text, std::string_view heading);
/// Where that part is, and how many # its heading has: 0 when it is not there.
struct PartPlace {
    size_t from = 0, to = 0, level = 0;
};
PartPlace PlaceUnder(std::string_view text, std::string_view heading);

} // namespace next
