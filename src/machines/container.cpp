#include "machines/container.h"
#include "platform/files.h"
#include "platform/process.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <mutex>
#include <ranges>
#include <thread>
#ifdef _WIN32
#include <dxgi.h>
#include <windows.h>
#else
#include <fstream>
#include <unistd.h>
#endif

namespace next {

struct ContainerWork::State {
    std::mutex mutex;
    std::condition_variable changed;
    std::string text;
    std::optional<ContainerQuestion> question;
    std::optional<ContainerAnswer> answer;
    std::optional<ReadyContainer> ready;
    std::string problem;
    bool isOver = false;
    bool isStopped = false;
    bool wasRefused = false;
};

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

constexpr const char* kMetadata = "devcontainer.metadata";
constexpr const char* kAnswers = "containers.json";
constexpr size_t kLongestName = 60;
constexpr unsigned long kAnswersTurn = 5000;
constexpr auto kLongestStart = 90s;
constexpr auto kLongestProbe = 10s;
/// The order of their life. The first one runs on this PC.
constexpr const char* kCommands[] = {"initializeCommand", "onCreateCommand", "updateContentCommand", "postCreateCommand", "postStartCommand", "postAttachCommand"};
constexpr size_t kLastOfCreation = 3;
#ifdef _WIN32
/// Its number as a maker of PCI devices.
constexpr unsigned kNvidia = 0x10de;
#endif

/// Ends the work. An empty problem is a No of the person, or a stop.
struct Halt {
    std::string problem;
};

/// FNV-1a, the same on every run. Neither a secret nor a proof, only to see a change.
std::string NumberOf(const std::string& text) {
    uint64_t number = 14695981039346656037ull;
    for (const char letter : text) number = (number ^ static_cast<unsigned char>(letter)) * 1099511628211ull;
    return std::format("{:016x}", number);
}

std::vector<std::string> LinesOf(const std::string& text) {
    std::vector<std::string> lines;
    for (const auto part : std::views::split(text, '\n')) {
        std::string line(part.begin(), part.end());
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) lines.push_back(std::move(line));
    }
    return lines;
}

std::string LastLine(const std::string& text) {
    const std::vector<std::string> lines = LinesOf(text);
    return lines.empty() ? "" : lines.back();
}

/// Why docker did not do it, without its advice to read its help and without the number of the container that did not start.
std::string ReasonOf(const ProgramResult& result) {
    std::vector<std::string> lines = LinesOf(result.errors.empty() ? result.output : result.errors);
    while (lines.size() > 1 && std::ranges::any_of(std::array{"Run 'docker", "See 'docker", "failed to start containers:"}, [&](const char* each) { return lines.back().starts_with(each); })) lines.pop_back();
    return lines.empty() ? std::format("code {}", result.code) : lines.back();
}

/// `program` without these variables, which env takes away.
Arguments WithoutVariables(const std::vector<std::string>& names, const Arguments& program) {
    Arguments all;
    if (!names.empty()) all.emplace_back("env");
    for (const std::string& name : names) all.insert(all.end(), {"-u", name});
    all.insert(all.end(), program.begin(), program.end());
    return all;
}

/// The names of the volumes among the mounts of a plan.
std::vector<std::string> VolumesOf(const std::vector<std::string>& mounts) {
    std::vector<std::string> names;
    for (const std::string& mount : mounts) {
        std::string type = "volume", source; // what docker takes when none is said
        for (const auto part : std::views::split(mount, ',')) {
            const std::string_view pair(part.begin(), part.end());
            const size_t middle = pair.find('=');
            if (middle == std::string_view::npos) continue;
            const std::string_view key = pair.substr(0, middle);
            if (key == "type") type = pair.substr(middle + 1);
            else if (key == "source" || key == "src") source = pair.substr(middle + 1);
        }
        if (type == "volume" && !source.empty()) names.push_back(source);
    }
    return names;
}

std::wstring WideOf(const std::string& text) { return PathFrom(text).wstring(); }

std::optional<std::string> OwnVariable(const std::string& name) {
#ifdef _WIN32
    const wchar_t* value = _wgetenv(WideOf(name).c_str());
    if (!value) return std::nullopt;
    const std::u8string text = fs::path(value).u8string(); // as it is: a \ of it can be of a password
    return std::string(text.begin(), text.end());
#else
    const char* value = std::getenv(name.c_str());
    return value ? std::optional<std::string>(value) : std::nullopt;
#endif
}

/// Asks the OS only, so the card is not used for it.
CardOfPc LookAtCard() {
    CardOfPc card;
#ifdef _WIN32
    IDXGIFactory1* factory = nullptr;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        IDXGIAdapter1* adapter = nullptr;
        for (UINT i = 0; factory->EnumAdapters1(i, &adapter) == S_OK; ++i) { // also the one of a laptop that has no screen
            DXGI_ADAPTER_DESC1 about{};
            card.isThere |= SUCCEEDED(adapter->GetDesc1(&about)) && about.VendorId == kNvidia;
            adapter->Release();
        }
        factory->Release();
    }
    std::array<wchar_t, MAX_PATH> system{};
    std::error_code problem;
    // A driver of now brings the part for Linux, and Windows shows this folder to WSL 2.
    card.hasDriver = GetSystemDirectoryW(system.data(), MAX_PATH) && fs::exists(fs::path(system.data()) / "lxss" / "lib" / "libcuda.so.1", problem);
#else
    std::error_code problem;
    for (const auto& entry : fs::directory_iterator("/sys/class/drm", problem)) {
        const fs::path vendor = entry.path() / "device" / "vendor";
        std::ifstream in(vendor);
        std::string id;
        if (in >> id && id == "0x10de") card.isThere = true;
    }
    card.hasDriver = fs::exists("/usr/lib/x86_64-linux-gnu/libcuda.so.1", problem) || fs::exists("/usr/lib64/libcuda.so.1", problem) || fs::exists("/usr/lib/libcuda.so.1", problem) || fs::exists("/dev/nvidiactl", problem);
#endif
    return card;
}

class Maker {
public:
    using State = ContainerWork::State;

    Maker(std::shared_ptr<State> state, ContainerPlaces places, bool attaches)
        : m_state(std::move(state)), m_places(std::move(places)), m_attaches(attaches), m_project(NumberOfProject(m_places.project)), m_file(NumberOf(PathText(m_places.file.lexically_relative(m_places.project)))) {}

    void Do(ContainerDeed deed) {
        WaitForTurn();
        if (deed == ContainerDeed::Open || deed == ContainerDeed::Rebuild) return Open(deed == ContainerDeed::Rebuild);
        Look(false);
        const std::vector<Json> all = Find();
        if (deed == ContainerDeed::Stop) {
            for (const Json& each : all) Must({"stop", IdOf(each)}, "The container did not stop");
            return Say(all.empty() ? "This project has no container." : "The container stopped.");
        }
        const bool takesVolumes = deed == ContainerDeed::TakeAwayWithVolumes;
        for (const Json& each : all) TakeOut(each, takesVolumes);
        TakeOutImage(ImageOfTag()); // of one that never started
        if (takesVolumes)
            for (const std::string& name : LinesOf(Ask({"volume", "ls", "--quiet", "--filter", Label(kProjectLabel, m_project), "--filter", Label(kFileLabel, m_file)}).output)) Must({"volume", "rm", name}, "The volume " + name + " was not deleted");
        Say("The container was taken away.");
    }

private:
    // ─── What it says and asks ──────────────────────────────────────────────

    void Say(const std::string& line) {
        const std::scoped_lock lock(m_state->mutex);
        m_state->text += line + "\r\n";
    }
    void SayTitle(const std::string& line) { Say("\x1b[1m" + line + "\x1b[0m"); }

    bool IsStopped() {
        const std::scoped_lock lock(m_state->mutex);
        return m_state->isStopped;
    }
    void EndWhenStopped() {
        if (IsStopped()) throw Halt{};
    }

    ContainerAnswer AskPerson(ContainerQuestion question) {
        std::unique_lock lock(m_state->mutex);
        m_state->question = std::move(question), m_state->answer.reset();
        m_state->changed.wait(lock, [&] { return m_state->answer || m_state->isStopped; });
        m_state->question.reset();
        if (!m_state->answer) throw Halt{};
        if (*m_state->answer == ContainerAnswer::No) {
            m_state->wasRefused = true;
            throw Halt{};
        }
        return *m_state->answer;
    }

    /// Two windows do not make the same container at the same time. Its turn ends when a terminal can open.
    void WaitForTurn() {
        if (m_places.store.empty()) return;
        const fs::path file = m_places.store / std::format("container-{}-{}", m_project, m_file);
        m_turn = std::make_unique<FileTurn>(file, 200);
        if (!m_turn->IsMine()) Say("Another window works on this container. Waiting for it...");
        while (!m_turn->IsMine()) {
            EndWhenStopped();
            m_turn = std::make_unique<FileTurn>(file, 500);
        }
    }

    /// Of the window whose commands set up this container, as long as they run.
    std::unique_ptr<FileTurn> TurnOfCommands(const std::string& container) const {
        return m_places.store.empty() ? nullptr : std::make_unique<FileTurn>(m_places.store / ("container-" + container.substr(0, 12)), 0);
    }

    // ─── Docker ─────────────────────────────────────────────────────────────

    Arguments WithContext(const Arguments& arguments) const {
        Arguments all{"--context", m_context};
        all.insert(all.end(), arguments.begin(), arguments.end());
        return all;
    }
    ProgramResult Ask(const Arguments& arguments) const { return RunProgram(m_places.docker, WithContext(arguments), m_places.project); }
    std::string Must(const Arguments& arguments, const std::string& problem) const {
        const ProgramResult result = Ask(arguments);
        if (result.code) throw Halt{problem + ": " + ReasonOf(result)};
        return result.output;
    }

    /// Runs it with its lines in the tab. Returns its code.
    unsigned long Show(const fs::path& program, const Arguments& arguments, const std::wstring& variables = {}) {
        ChildProcess child;
        if (!child.StartWithChildren(program, arguments, m_places.project, variables)) throw Halt{PathText(program.filename()) + " did not start"};
        while (child.IsRunning()) {
            for (const std::string& line : child.ReadLines()) Say(InUtf8(line));
            if (IsStopped()) child.Kill(), throw Halt{};
            std::this_thread::sleep_for(20ms);
        }
        for (const std::string& line : child.ReadLastLines()) Say(InUtf8(line));
        return child.ExitCode();
    }

    /// Where it is set to, and if it runs. Starts it after a yes of the person.
    void Look(bool mayStart) {
        DockerState state = LookAtDocker(m_places.docker);
        m_context = state.context;
        if (state.isStopped && mayStart) {
            const fs::path desktop = FindDockerDesktop(m_places.docker);
            if (desktop.empty()) throw Halt{"Docker does not run. Start it and try again."};
            AskPerson({ContainerQuestion::Kind::StartDocker, "Docker is installed and does not run. It takes memory of this PC while it runs.", {}});
            if (!OpenProgram(desktop, {})) throw Halt{"Docker Desktop did not start."};
            Say("Waiting for Docker to start, at most 90 seconds...");
            for (const auto giveUp = std::chrono::steady_clock::now() + kLongestStart; state.isStopped; state = LookAtDocker(m_places.docker)) {
                if (std::chrono::steady_clock::now() > giveUp) throw Halt{"Docker did not start in 90 seconds. Its own window says more."};
                EndWhenStopped();
                std::this_thread::sleep_for(1s);
            }
            m_context = state.context;
        }
        if (!state.problem.empty()) throw Halt{state.problem};
    }

    static std::string Label(const char* name, const std::string& value) { return std::format("label={}={}", name, value); }
    static std::string IdOf(const Json& container) { return container.at("Id").get<std::string>(); }
    static std::string LabelOf(const Json& container, const char* name) {
        const Json labels = container.at("Config").value("Labels", Json()); // an image without one has no field for them
        return labels.is_object() ? labels.value(name, "") : "";
    }
    bool IsOurs(const Json& container) const { return LabelOf(container, kProjectLabel) == m_project && LabelOf(container, kFileLabel) == m_file; }

    /// Those with our labels, the newest first.
    std::vector<Json> Find() const {
        std::vector<Json> all;
        for (const std::string& id : LinesOf(Must({"ps", "--all", "--quiet", "--no-trunc", "--filter", Label(kProjectLabel, m_project), "--filter", Label(kFileLabel, m_file)}, "Docker did not list its containers"))) {
            const Json answer = Json::parse(Ask({"container", "inspect", id}).output, nullptr, false);
            if (answer.is_array() && !answer.empty() && IsOurs(answer[0])) all.push_back(answer[0]);
        }
        std::ranges::sort(all, std::greater(), [](const Json& each) { return each.value("Created", ""); });
        return all;
    }

    std::string Tag() const { return std::format("nexteditor-{}-{}", m_project, m_file); }

    void TakeOut(const Json& container, bool withVolumes) const {
        Arguments arguments{"rm", "--force"};
        if (withVolumes) arguments.emplace_back("--volumes"); // only those without a name
        arguments.push_back(IdOf(container));
        Must(arguments, "The container was not deleted");
        if (container.at("Config").value("Image", "") == Tag()) TakeOutImage(container.value("Image", ""));
    }

    /// The image that was built last, by its id. Empty when there is none.
    std::string ImageOfTag() const {
        const Json answer = Json::parse(Ask({"image", "inspect", Tag()}).output, nullptr, false);
        return answer.is_array() && !answer.empty() ? answer[0].value("Id", "") : "";
    }
    /// It stays when something uses it.
    void TakeOutImage(const std::string& id) const {
        if (!id.empty()) Ask({"image", "rm", id});
    }

    // ─── What the person said before ────────────────────────────────────────

    Json Kept() const {
        Json all = m_places.store.empty() ? Json() : Json::parse(ReadFile(m_places.store / kAnswers), nullptr, false);
        return all.is_object() ? all : Json::object();
    }
    template <typename Change>
    void Keep(Change change) const {
        if (m_places.store.empty()) return;
        const FileTurn turn(m_places.store / kAnswers, kAnswersTurn);
        Json all = Kept();
        Json& here = all[m_project + "-" + m_file];
        if (!here.is_object()) here = Json::object();
        change(here);
        WriteWhole(m_places.store / kAnswers, all.dump(1));
    }
    Json KeptHere() const {
        const Json here = Kept().value(m_project + "-" + m_file, Json());
        return here.is_object() ? here : Json::object();
    }

    /// Returns if what reaches out is left away. An answer counts for exactly these lines and what they mean here.
    bool AskReaches(const std::vector<ContainerReach>& all, bool isOfImage, bool asksAgain) {
        std::vector<ContainerReach> own;
        std::ranges::copy_if(all, std::back_inserter(own), [&](const ContainerReach& each) { return each.isOfImage == isOfImage; });
        if (own.empty()) return false;
        Json lines = Json::array();
        std::string values;
        for (const ContainerReach& each : own) lines.push_back({each.what, each.line}), values += each.value + '\0';
        const char* part = isOfImage ? "image" : "file";
        const Json before = KeptHere().value(part, Json::object());
        const bool isSame = before.value("lines", Json()) == lines && before.value("number", "") == NumberOf(values);
        const bool wasWithout = before.value("answer", "") == "without";
        if (isSame && !(asksAgain && wasWithout)) return wasWithout;
        const std::string from = isOfImage ? "the image" : PathText(m_places.file.lexically_relative(m_places.project));
        const bool isWithout = AskPerson({ContainerQuestion::Kind::Reaches, std::format("The container of {} reaches this PC. From {}:", NameOfContainer(m_places.project, m_places.file), from), own}) == ContainerAnswer::Without;
        Keep([&](Json& kept) { kept[part] = {{"lines", lines}, {"number", NumberOf(values)}, {"answer", isWithout ? "without" : "yes"}}; });
        return isWithout;
    }

    // ─── Make and start ─────────────────────────────────────────────────────

    ContainerPlan Read(const std::string& label, ContainerWithout without) const {
        ContainerPlan plan = ReadDevcontainer(m_text, label, {m_places.project, m_places.file, m_project + m_file, OwnVariable}, without);
        if (!plan.problem.empty()) throw Halt{plan.problem};
        return plan;
    }

    /// Which of the three that a container needs for the card is missing. Empty when none is.
    std::string LackOfCard() const {
        const CardOfPc card = m_places.card ? *m_places.card : LookAtCard();
        if (!card.isThere) return "this PC has no NVIDIA card";
        if (!Ask({"info", "--format", "{{.KernelVersion}}"}).output.contains("WSL2")) return "Docker does not run with WSL 2, which is a setting of Docker Desktop";
        return card.hasDriver ? "" : "the driver of the NVIDIA card is too old for it, so a new one has to be installed";
    }
    /// Before anything is downloaded for what the file says, and again when the label of the image is known.
    void DecideCard(ContainerPlan& plan) {
        if (plan.card == CardUse::None) return;
        if (!m_lackOfCard) m_lackOfCard = LackOfCard();
        if (m_lackOfCard->empty()) return;
        if (plan.card == CardUse::Needed) throw Halt{"The container needs the card, and " + *m_lackOfCard + "."};
        if (!std::exchange(m_isLackSaid, true)) Say("The container starts without the card: " + *m_lackOfCard + ".");
        plan.card = CardUse::None;
    }

    /// Gives the image as `docker image inspect` says it.
    Json GetImage(const ContainerPlan& plan, const std::vector<Json>& before) {
        const bool isBuilt = plan.image.empty();
        const std::string name = isBuilt ? Tag() : plan.image;
        if (isBuilt) {
            const std::string last = ImageOfTag();
            SayTitle("Building the image");
            // The builder of this context: another one can be of another PC, which would get the sources.
            if (Show(m_places.docker, WithContext(BuildArguments(plan, name)), VariablesWith({L"BUILDX_BUILDER"}, {L"BUILDX_BUILDER=" + WideOf(m_context)}))) throw Halt{"The image was not built. The container of before stays."};
            // One that no container came of has no name now, so nobody would find it again.
            if (last != ImageOfTag() && std::ranges::none_of(before, [&](const Json& each) { return each.value("Image", "") == last; })) TakeOutImage(last);
        } else if (Ask({"image", "inspect", name}).code) {
            SayTitle("Getting the image " + name);
            if (Show(m_places.docker, WithContext({"pull", name}))) throw Halt{"The image was not fetched. The container of before stays."};
        }
        const Json answer = Json::parse(Must({"image", "inspect", name}, "The image is not there"), nullptr, false);
        if (!answer.is_array() || answer.empty()) throw Halt{"Docker does not say what the image is."};
        return answer[0];
    }

    /// The new one takes the place of those of before only when it runs. Returns its id.
    std::string Create(const ContainerPlan& plan, const Json& image, const std::string& state, const std::vector<Json>& before) {
        const Labels labels{{kProjectLabel, m_project}, {kFileLabel, m_file}, {kStateLabel, state}};
        for (const std::string& name : VolumesOf(plan.mounts))
            if (Ask({"volume", "inspect", name}).code) Must({"volume", "create", "--label", std::format("{}={}", kProjectLabel, m_project), "--label", std::format("{}={}", kFileLabel, m_file), name}, "The volume " + name + " was not made");
        Arguments usual;
        for (const char* part : {"Entrypoint", "Cmd"})
            if (const Json& list = image.at("Config").value(part, Json()); list.is_array())
                for (const Json& each : list) usual.push_back(each.get<std::string>());
        SayTitle("Making the container");
        // Its ports and its name have to be free.
        for (const Json& each : before) Must({"stop", IdOf(each)}, "The container of before did not stop"), Ask({"rename", IdOf(each), "nexteditor-old-" + IdOf(each).substr(0, 12)});
        const ProgramResult created = Ask(CreateArguments(plan, plan.image.empty() ? Tag() : plan.image, labels, usual));
        const std::string id = created.code ? "" : LastLine(created.output);
        const ProgramResult started = created.code ? created : Ask({"start", id});
        if (started.code) {
            if (!id.empty()) Ask({"rm", "--force", id});
            for (const Json& each : before) {
                Ask({"rename", IdOf(each), each.value("Name", "/").substr(1)});
                if (each.at("State").value("Running", false)) Ask({"start", IdOf(each)});
            }
            throw Halt{"The container did not start: " + ReasonOf(started) + (before.empty() ? "" : ". The one of before is back.")};
        }
        m_commands = TurnOfCommands(id);
        Keep([&](Json& kept) { kept["unfinished"] = id; });
        for (const Json& each : before) TakeOut(each, false);
        return id;
    }

    void Open(bool rebuilds) {
        m_text = ReadFile(m_places.file);
        ContainerWithout without;
        ContainerPlan plan = Read("", without);
        for (const std::string& name : plan.notUsed) Say(std::format("Not used: \"{}\"", name));
        Look(true);
        const std::vector<Json> before = Find();
        const bool makes = rebuilds || before.empty(), starts = makes || !before.front().at("State").value("Running", false);
        without.ofFile = AskReaches(plan.reaches, false, rebuilds);
        plan = Read("", without);
        EndWhenStopped();
        if (makes) DecideCard(plan);
        if (starts) RunHere(plan);
        Json image;
        if (makes && !plan.features.empty()) AskFeatures(plan.features);
        if (makes) image = GetImage(plan, before);
        const std::string label = makes ? LabelOf(image, kMetadata) : LabelOf(before.front(), kMetadata);
        plan = Read(label, without);
        without.ofImage = AskReaches(plan.reaches, true, rebuilds);
        plan = Read(label, without);
        if (makes) DecideCard(plan);
        EndWhenStopped();

        const std::string state = NumberOf(m_text + '\0' + (plan.dockerfile.empty() ? "" : ReadFile(plan.dockerfile)) + (without.ofFile ? "f" : "") + (without.ofImage ? "i" : ""));
        const std::string id = makes ? Create(plan, image, state, before) : IdOf(before.front());
        if (!makes && starts) Must({"start", id}, "The container did not start");
        m_ready = {.context = m_context, .run = {.container = id, .user = plan.remoteUser, .folder = plan.workspaceFolder, .variables = {}, .run = {}}, .without = {}, .ports = plan.ports, .stopsWithWindow = plan.stopsWithWindow, .notice = {}};
        if (!makes && LabelOf(before.front(), kStateLabel) != state) m_ready.notice = "The container is older than its file. The command \"Container: Rebuild\" makes it anew";
        else if (!makes && KeptHere().value("unfinished", "") == id) m_ready.notice = TurnOfCommands(id)->IsMine() ? "The commands that set up this container did not end. The command \"Container: Rebuild\" begins again" : "Another window still runs the commands that set up this container";
        GetVariables(plan);
        RunInside(plan, makes, starts);
    }

    void AskFeatures(const std::vector<std::string>& features) {
        std::string names;
        for (const std::string& each : features) names += (names.empty() ? "" : ", ") + each;
        AskPerson({ContainerQuestion::Kind::Features, std::format("This file adds {} {} ({}). NextEditor cannot add them yet.", features.size(), features.size() == 1 ? "Feature" : "Features", names), {}});
    }

    // ─── Commands of the file ───────────────────────────────────────────────

    static const ContainerCommand* CommandOf(const ContainerPlan& plan, std::string_view name) {
        const auto found = std::ranges::find(plan.commands, name, &ContainerCommand::name);
        return found == plan.commands.end() ? nullptr : &*found;
    }

    static Arguments ListOf(const Json& list) {
        Arguments all;
        for (const Json& each : list) all.push_back(each.is_string() ? each.get<std::string>() : each.dump());
        return all;
    }

    /// initializeCommand, on this PC. Its person said yes to it, or it is not in the plan.
    void RunHere(const ContainerPlan& plan) {
        const ContainerCommand* command = CommandOf(plan, kCommands[0]);
        if (!command) return;
        SayTitle("Running initializeCommand on this PC");
        const Json parts = command->command.is_object() ? command->command : Json::object({{"", command->command}});
        for (const auto& [name, each] : parts.items()) {
            unsigned long code = 0;
            if (each.is_array()) {
                Arguments line = ListOf(each);
#ifdef _WIN32
                const fs::path program = line.empty() ? fs::path() : FindProgram(WideOf(line.front() + (PathFrom(line.front()).has_extension() ? "" : ".exe")).c_str());
                if (program.empty()) throw Halt{std::format("initializeCommand names \"{}\", which is no program (.exe) of this PC", line.empty() ? "" : line.front())};
#else
                const fs::path program = line.empty() ? fs::path() : FindProgram(WideOf(line.front()).c_str());
                if (program.empty()) throw Halt{std::format("initializeCommand names \"{}\", which is no program of this PC", line.empty() ? "" : line.front())};
#endif
                line.erase(line.begin());
                code = Show(program, line);
            } else {
#ifdef _WIN32
                // Our quotes around each argument are not the ones that cmd reads, so the first cmd starts a second one with the line that it
                // wants. That one puts the text in its line before it reads the line, so it arrives as it is. What is between % in the text
                // would stay, so Windows puts that in first.
                const std::wstring text = WideOf(each.get<std::string>());
                const fs::path shell = FindProgram(L"cmd.exe");
                std::wstring whole(32768, L'\0');
                whole.resize(std::max<size_t>(ExpandEnvironmentStringsW(text.c_str(), whole.data(), static_cast<DWORD>(whole.size())), 1) - 1);
                code = Show(shell, {"/d", "/c", "%NEXT_SHELL%"}, VariablesWith({}, {L"NEXT_SHELL=" + shell.native() + L"\" /d /s /c \"%NEXT_COMMAND%\"", L"NEXT_COMMAND=" + whole}));
#else
                code = Show("/bin/sh", {"-c", each.get<std::string>()});
#endif
            }
            if (code) throw Halt{std::format("initializeCommand ended with code {}", code)};
        }
    }

    /// The variables of the container and those of remoteEnv, and for the commands also those that the shell of the user sets.
    void GetVariables(const ContainerPlan& plan) {
        const Json answer = Json::parse(Must({"container", "inspect", m_ready.run.container}, "The container is gone"), nullptr, false);
        std::map<std::string, std::string> own;
        for (const std::string& each : ListOf(answer.at(0).at("Config").value("Env", Json::array())))
            if (const size_t middle = each.find('='); middle != std::string::npos) own[each.substr(0, middle)] = each.substr(middle + 1);
        for (const auto& [name, value] : plan.remoteEnv) value ? void(m_ready.run.variables[name] = WithContainerVariables(*value, own)) : m_ready.without.push_back(name);
        m_ofCommands = m_ready.run.variables;
        const bool isLogin = plan.userEnvProbe.starts_with("login"), isInteractive = plan.userEnvProbe == "loginInteractiveShell" || plan.userEnvProbe == "interactiveShell";
        if (plan.commands.empty() || (!isLogin && !isInteractive)) return;
        constexpr const char* kMark = "nexteditor-variables";
        // cat opens its own variables. Of the shell there are only those of before its profile, also by "<", which it opens itself.
        const std::string probe = std::format("s=$(grep \"^$(id -un):\" /etc/passwd | cut -d: -f7); [ -x \"$s\" ] || s=/bin/sh; exec \"$s\" -{}{}c 'echo {}; cat /proc/self/environ | tr \"\\n\\0\" \"\\001\\n\"; echo {}'", isLogin ? "l" : "", isInteractive ? "i" : "", kMark, kMark);
        ContainerRun run = m_ready.run;
        ChildProcess child;
        if (!child.StartWithChildren(m_places.docker, WithContext(ExecArguments(run, WithoutVariables(m_ready.without, {"/bin/sh", "-c", probe}))), m_places.project)) return;
        int marks = 0;
        const auto giveUp = std::chrono::steady_clock::now() + kLongestProbe;
        for (bool isRunning = true; isRunning && marks < 2; std::this_thread::sleep_for(20ms)) {
            isRunning = child.IsRunning();
            for (const std::string& line : child.ReadLines()) {
                if (line.starts_with(kMark)) ++marks;
                else if (const size_t middle = line.find('='); marks == 1 && middle != std::string::npos && middle) {
                    const std::string name = line.substr(0, middle);
                    if (name == "PWD" || name == "SHLVL" || name == "_" || m_ready.run.variables.contains(name)) continue;
                    std::string value = line.substr(middle + 1);
                    std::ranges::replace(value, '\1', '\n'); // as the probe wrote the ends of lines in it
                    m_ofCommands[name] = value;
                }
            }
            if (std::chrono::steady_clock::now() > giveUp || IsStopped()) break;
        }
        child.Kill();
    }

    void GiveReady() {
        m_turn.reset(); // what still runs can take minutes, and another window can come in meanwhile
        const std::scoped_lock lock(m_state->mutex);
        if (!std::exchange(m_isGiven, true)) m_state->ready = m_ready;
    }

    /// Returns the code of the one that failed, 0 for none. Those of an object run at the same time.
    unsigned long RunOne(const Json& command) {
        const auto run = [&](const Json& each) {
            ContainerRun inside = m_ready.run;
            inside.variables = m_ofCommands;
            return Show(m_places.docker, WithContext(ExecArguments(inside, WithoutVariables(m_ready.without, each.is_array() ? ListOf(each) : Arguments{"/bin/sh", "-c", each.get<std::string>()}))));
        };
        if (!command.is_object()) return run(command);
        std::mutex mutex;
        unsigned long failed = 0;
        bool isHalted = false;
        std::vector<std::jthread> all;
        for (const auto& [name, each] : command.items())
            all.emplace_back([&, each = each] {
                unsigned long code = 1;
                bool halts = false;
                try {
                    code = run(each);
                } catch (const Halt&) {
                    halts = true;
                }
                const std::scoped_lock lock(mutex);
                if (code && !failed) failed = code;
                isHalted |= halts;
            });
        all.clear(); // waits for them
        if (isHalted) EndWhenStopped();
        return failed;
    }

    void RunInside(const ContainerPlan& plan, bool isNew, bool starts) {
        const auto waited = static_cast<size_t>(std::ranges::find(kCommands, plan.waitFor, [](const char* each) { return std::string(each); }) - std::begin(kCommands));
        if (waited == 0) GiveReady();
        for (size_t i = 1; i < std::size(kCommands); ++i) {
            const bool isDue = i <= kLastOfCreation ? isNew : i == kLastOfCreation + 1 ? starts : m_attaches;
            if (const ContainerCommand* command = CommandOf(plan, kCommands[i]); command && isDue) {
                SayTitle(std::format("Running {}", kCommands[i]));
                if (const unsigned long code = RunOne(command->command)) {
                    GiveReady(); // the person has to go in to see why
                    throw Halt{std::format("{} ended with code {}, so the commands after it did not run", kCommands[i], code)};
                }
            }
            if (i == kLastOfCreation && isNew) {
                Keep([&](Json& kept) {
                    if (kept.value("unfinished", "") == m_ready.run.container) kept.erase("unfinished"); // another window can have made a new one
                });
                m_commands.reset();
            }
            if (i == waited) GiveReady();
        }
        GiveReady();
    }

    std::shared_ptr<State> m_state;
    ContainerPlaces m_places;
    bool m_attaches;
    std::string m_project, m_file, m_context, m_text;
    ReadyContainer m_ready;
    bool m_isGiven = false, m_isLackSaid = false;
    std::optional<std::string> m_lackOfCard;
    std::unique_ptr<FileTurn> m_turn, m_commands;
    std::map<std::string, std::string> m_ofCommands;
};

} // namespace

void ContainerWork::Start(ContainerDeed deed, const ContainerPlaces& places, bool attaches) {
    m_state = std::make_shared<State>();
    std::thread([state = m_state, deed, places, attaches] {
        std::string problem;
        try {
            Maker(state, places, attaches).Do(deed);
        } catch (const Halt& halt) {
            problem = halt.problem;
        } catch (const std::exception& wrong) { // an answer of Docker without a part that it always has
            problem = std::string("Docker said something that NextEditor does not know: ") + wrong.what();
        }
        const std::scoped_lock lock(state->mutex);
        state->problem = problem, state->isOver = true;
    }).detach();
}

std::string ContainerWork::TakeText() {
    if (!m_state) return "";
    const std::scoped_lock lock(m_state->mutex);
    return std::exchange(m_state->text, {});
}

std::optional<ContainerQuestion> ContainerWork::Question() const {
    if (!m_state) return {};
    const std::scoped_lock lock(m_state->mutex);
    return m_state->answer ? std::nullopt : m_state->question;
}

void ContainerWork::Answer(ContainerAnswer answer) {
    if (!m_state) return;
    const std::scoped_lock lock(m_state->mutex);
    if (m_state->question) m_state->answer = answer;
    m_state->changed.notify_all();
}

std::optional<ReadyContainer> ContainerWork::TakeReady() {
    if (!m_state) return {};
    const std::scoped_lock lock(m_state->mutex);
    return std::exchange(m_state->ready, {});
}

bool ContainerWork::IsOver() const {
    if (!m_state) return true;
    const std::scoped_lock lock(m_state->mutex);
    return m_state->isOver;
}

std::string ContainerWork::Problem() const {
    if (!m_state) return "";
    const std::scoped_lock lock(m_state->mutex);
    return m_state->problem;
}

bool ContainerWork::WasRefused() const {
    if (!m_state) return false;
    const std::scoped_lock lock(m_state->mutex);
    return m_state->wasRefused;
}

void ContainerWork::Stop() {
    if (!m_state) return;
    const std::scoped_lock lock(m_state->mutex);
    m_state->isStopped = true;
    m_state->changed.notify_all();
}

std::string NumberOfProject(const fs::path& project) {
    const std::string name = NameOfFolder(project);
    return name.substr(name.rfind('-') + 1);
}

std::string NameOfContainer(const fs::path& project, const fs::path& file) {
    const ContainerPlan plan = ReadDevcontainer(ReadFile(file), "", {project, file, "", OwnVariable});
    if (!plan.name.empty()) {
        // Anybody can have written it, so it has no second line that looks like words of the editor.
        std::string name = plan.name;
        std::ranges::replace_if(name, [](char each) { return static_cast<unsigned char>(each) < ' ' || each == 0x7f; }, ' ');
        if (name.size() <= kLongestName) return name;
        size_t end = kLongestName;
        while (end && (static_cast<unsigned char>(name[end]) & 0xC0) == 0x80) --end;
        return name.substr(0, end) + "...";
    }
    const bool hasFolder = file.parent_path().parent_path().filename() == ".devcontainer";
    return PathText(hasFolder ? file.parent_path().filename() : project.filename());
}

Arguments TerminalArguments(const ReadyContainer& ready, const std::string& run) {
    ContainerRun inside = ready.run;
    inside.run = run, inside.hasTerminal = true;
    Arguments all{"--context", ready.context};
    for (const std::string& each : ExecArguments(inside, WithoutVariables(ready.without, ShellInContainer()))) all.push_back(each);
    return all;
}

} // namespace next
