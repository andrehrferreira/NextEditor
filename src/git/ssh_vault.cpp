#include "git/ssh_vault.h"
#include "agent/accounts.h"
#include "app/app.h"
#include "git/askpass.h"
#include "platform/crash_report.h"
#include "platform/files.h"
#include "platform/host.h"
#include "platform/json_text.h"
#include "platform/process.h"
#include "platform/secret_text.h"
#include "settings/settings.h"
#include "ui/icons.h"
#include "ui/secret_field.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <cwctype>
#include <deque>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <utility>
#include <windows.h>

#include <bcrypt.h>
#include <imgui_internal.h>
#include <sddl.h>
#include <shlobj.h>
#include <tlhelp32.h>

namespace next {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr const char* kSource = "SSH";
/// A question that nobody answers fails after this, so that a push of an agent does not wait forever.
constexpr auto kLongestQuestion = std::chrono::minutes(10);
/// How often a question looks if the program that asked is still there.
constexpr auto kLooksAgain = std::chrono::milliseconds(300);
/// No passphrase is kept for longer, whatever the settings or the file say. In seconds.
constexpr int64_t kLongestKept = 24 * 3600;
/// How often a window looks at the file of what is kept, for what expired and for what another window typed or locked.
constexpr auto kLooksAtFile = std::chrono::milliseconds(500);
/// How many looks in a row fail before the log says so. A single one fails while another window writes.
constexpr int kUnreadable = 5;
/// How long a window waits for another one that writes, in milliseconds.
constexpr unsigned long kLongestTurn = 300;
/// A file that could not be written or deleted is tried again after this.
constexpr auto kWritesAgain = std::chrono::minutes(1);
/// Another window may be reading the file at the moment that it is deleted.
constexpr int kTries = 10;
constexpr unsigned long kBetweenTries = 10;

/// A process, with when it began: Windows gives the number of one that ended to another.
using ProcessKey = std::pair<DWORD, ULONGLONG>;

/// A passphrase counts from when it was typed. One that was typed later than now, or for longer than the longest time, does not.
bool IsInTime(int64_t typed, int64_t until) {
    const int64_t now = Now();
    return typed <= now && now < until && until <= typed + kLongestKept;
}

/// A passphrase that the person unlocked, until it expires.
struct Kept {
    /// The key as ssh named it.
    std::string key;
    std::unique_ptr<SecretText> secret;
    Clock::time_point until;
    /// When the person typed it, and until when it is kept, in seconds since 1970. Nothing changes them after.
    int64_t typed = 0;
    int64_t untilClock = 0;
    /// The ssh that got it. The same one asks again only when it did not open the key.
    std::set<ProcessKey> given;
    /// It is in the file, so it goes when another window takes it out of there.
    bool isShared = false;

    /// Both clocks count, so that neither a sleep of the computer nor a change of its clock makes it last longer.
    bool IsCurrent() const { return Clock::now() < until && IsInTime(typed, untilClock); }
};

/// What ssh asked, taken apart.
struct Asked {
    bool isPassphrase = false;
    /// ssh says this when the passphrase that it got did not open the key.
    bool isRetry = false;
    std::string key;
};

std::string RandomHex(size_t bytes) {
    std::vector<unsigned char> random(bytes);
    BCryptGenRandom(nullptr, random.data(), static_cast<ULONG>(random.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    std::string text;
    for (const unsigned char each : random) text += std::format("{:02x}", each);
    return text;
}

/// The next line of a text, which goes on after it.
std::string_view TakeLine(std::string_view& text) {
    const size_t end = std::min(text.find('\n'), text.size());
    const std::string_view line = text.substr(0, end);
    text.remove_prefix(std::min(end + 1, text.size()));
    return line;
}

/// 0, which is long over, when it is not a number.
int64_t TimeOf(std::string_view text) {
    int64_t time = 0;
    std::from_chars(text.data(), text.data() + text.size(), time);
    return time;
}

std::wstring Wide(std::string_view ascii) { return std::wstring(ascii.begin(), ascii.end()); }

/// The same text, in a time that does not tell how much of it matched.
bool IsSame(std::string_view one, std::string_view other) {
    if (one.size() != other.size()) return false;
    unsigned char difference = 0;
    for (size_t i = 0; i < one.size(); ++i) difference |= static_cast<unsigned char>(one[i] ^ other[i]);
    return difference == 0;
}

/// "Enter passphrase for key '/d/keys/id_rsa': " of ssh, "Enter passphrase for k: " of ssh-add, and the same
/// after "Bad passphrase, try again for".
Asked Parse(std::string_view asked) {
    constexpr std::string_view kFirst = "Enter passphrase for ", kAgain = "Bad passphrase, try again for ", kKey = "key ", kConfirm = " (will confirm each use)";
    Asked result;
    while (!asked.empty() && (asked.back() == ' ' || asked.back() == '\n' || asked.back() == '\r')) asked.remove_suffix(1);
    if (asked.starts_with(kFirst)) asked.remove_prefix(kFirst.size());
    else if (asked.starts_with(kAgain)) asked.remove_prefix(kAgain.size()), result.isRetry = true;
    else return result;
    if (!asked.ends_with(':')) return result;
    asked.remove_suffix(1);
    if (asked.ends_with(kConfirm)) asked.remove_suffix(kConfirm.size());
    if (asked.starts_with(kKey) && asked.size() > kKey.size() && (asked[kKey.size()] == '\'' || asked[kKey.size()] == '"')) asked.remove_prefix(kKey.size());
    if (asked.size() >= 2 && (asked.front() == '\'' || asked.front() == '"') && asked.back() == asked.front()) asked = asked.substr(1, asked.size() - 2);
    result.isPassphrase = !asked.empty() && !asked.contains('\n'); // what is kept has a line for each key
    result.key = asked;
    return result;
}

/// The file of a key as Windows names it: "/d/keys/id_rsa" of the ssh of Git is "d:/keys/id_rsa".
std::string KeyFile(std::string_view key) {
    std::string file(key);
    std::ranges::replace(file, '\\', '/');
    if (file.starts_with("/cygdrive/")) file.erase(0, 9);
    if (file.size() >= 3 && file[0] == '/' && std::isalpha(static_cast<unsigned char>(file[1])) && file[2] == '/') file = std::string(1, file[1]) + ":" + file.substr(2);
    return file;
}

/// What tells two names of the same key apart from those of others: the file, without case.
std::string KeyName(std::string_view key) {
    std::string name = KeyFile(key);
    std::ranges::transform(name, name.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    return name;
}

std::string FileName(std::string_view key) { return PathText(fs::path(KeyFile(key)).filename()); }

/// The whole path of a program, in small letters with "\", to compare.
std::wstring Compared(const fs::path& path) {
    std::wstring text = path.lexically_normal().make_preferred().wstring();
    std::ranges::transform(text, text.begin(), [](wchar_t letter) { return static_cast<wchar_t>(std::towlower(letter)); });
    return text;
}

/// A process that runs now, with when it began, so that a number that Windows gave again to another one is seen.
struct Running {
    std::wstring image;
    ULONGLONG began = 0;
};

Running RunningOf(DWORD id) {
    Running running;
    const HANDLE process = id ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id) : nullptr;
    if (!process) return running;
    wchar_t path[MAX_PATH * 2] = {};
    DWORD size = MAX_PATH * 2;
    if (QueryFullProcessImageNameW(process, 0, path, &size)) running.image.assign(path, size);
    FILETIME began{}, ended{}, kernel{}, user{};
    if (GetProcessTimes(process, &began, &ended, &kernel, &user)) running.began = (static_cast<ULONGLONG>(began.dwHighDateTime) << 32) | began.dwLowDateTime;
    CloseHandle(process);
    return running;
}

/// The number of the parent of each process.
std::map<DWORD, DWORD> Parents() {
    std::map<DWORD, DWORD> parents;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return parents;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof entry;
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) parents[entry.th32ProcessID] = entry.th32ParentProcessID;
    CloseHandle(snapshot);
    return parents;
}

/// Who asks on the pipe: nextaskpass, and the program that started it.
struct Asker {
    std::wstring program;
    std::wstring parent;
    /// The first process of that program: the ssh of Git makes a copy of itself for each question.
    ProcessKey first;
};

Asker AskerOn(HANDLE pipe) {
    Asker asker;
    ULONG id = 0;
    if (!GetNamedPipeClientProcessId(pipe, &id)) return asker;
    constexpr int kDeepest = 8;
    std::map<DWORD, DWORD> parents = Parents();
    DWORD at = parents[id];
    Running under = RunningOf(id), running = RunningOf(at);
    asker.program = under.image;
    for (int depth = 0; depth < kDeepest; ++depth) {
        if (!running.began || running.began > under.began) break; // a later one only has the number of the true parent
        if (depth && running.image != asker.parent) break;
        asker.parent = running.image;
        asker.first = {at, running.began};
        under = std::move(running);
        at = parents[at];
        running = RunningOf(at);
    }
    return asker;
}

std::wstring UserSid() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return L"";
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<unsigned char> user(size);
    std::wstring sid;
    wchar_t* text = nullptr;
    if (GetTokenInformation(token, TokenUser, user.data(), size, &size) && ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(user.data())->User.Sid, &text)) sid = text, LocalFree(text);
    CloseHandle(token);
    return sid;
}

/// The ssh programs of Git and of Windows, which read the answer themselves and never show it. Another program that asks is
/// refused: a script or an agent would get what the person types. Only ssh takes what is kept. ssh-add would give the key to
/// an ssh-agent that keeps it for longer, and ssh-keygen can take the passphrase off, so those two always ask the person.
std::vector<fs::path> SshPrograms() {
    std::vector<fs::path> programs;
    const auto add = [&](const fs::path& folder) {
        for (const wchar_t* name : {L"ssh.exe", L"ssh-add.exe", L"ssh-keygen.exe"})
            if (std::error_code problem; fs::is_regular_file(folder / name, problem)) programs.push_back(folder / name);
    };
    // git.exe is in cmd/, bin/ or mingw64/bin/ of the folder of Git, and its ssh in usr/bin/.
    for (fs::path folder = FindGit().parent_path(); !folder.empty() && folder != folder.root_path(); folder = folder.parent_path())
        if (std::error_code problem; fs::is_regular_file(folder / "usr/bin/ssh.exe", problem)) {
            add(folder / "usr/bin");
            break;
        }
    wchar_t system[MAX_PATH] = {};
    if (GetSystemDirectoryW(system, MAX_PATH)) add(fs::path(system) / "OpenSSH");
    return programs;
}

/// The file of what is kept, for all the windows with this store. Windows may take the store of the person along to other
/// computers, so for that one the file is in the folder of the user that stays here. None for a check without a store.
fs::path KeptFile() {
    const fs::path& settings = GetSettings().Path(SettingLayer::Editor);
    if (settings.empty()) return {};
    const fs::path store = settings.parent_path();
    wchar_t moving[MAX_PATH] = {}, staying[MAX_PATH] = {};
    const bool isOfPerson = SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, moving)) && SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, staying)) &&
                            Compared(store) == Compared(fs::path(moving) / "NextEditor");
    return (isOfPerson ? fs::path(staying) / "NextEditor" : store) / "ssh-keys.dat";
}

/// Deletes what an editor that crashed in the middle of a write left beside the file.
void RemoveUnfinished(const fs::path& file) {
    const FileTurn turn(file, kLongestTurn);
    if (!turn.IsMine()) return;
    std::error_code problem, ignored;
    for (const fs::directory_entry& entry : fs::directory_iterator(file.parent_path(), problem))
        if (entry.path().extension() == ".new" && entry.path().filename().wstring().starts_with(file.filename().wstring() + L".")) fs::remove(entry.path(), ignored);
}

/// ssh-keygen beside the first ssh, which checks a passphrase before it is kept.
fs::path KeygenOf(const std::vector<fs::path>& programs) {
    for (const fs::path& program : programs)
        if (std::error_code problem; fs::is_regular_file(program.parent_path() / "ssh-keygen.exe", problem)) return program.parent_path() / "ssh-keygen.exe";
    return {};
}

/// The variables of the editor, with another value for one of them.
std::wstring VariablesWith(std::wstring_view name, std::wstring_view value) {
    std::wstring all;
    const std::wstring start = std::wstring(name) + L"=";
    wchar_t* const own = GetEnvironmentStringsW();
    for (const wchar_t* each = own; *each; each += std::wcslen(each) + 1)
        if (!std::wstring_view(each).starts_with(start)) all.append(each).push_back(L'\0');
    FreeEnvironmentStringsW(own);
    return all.append(start).append(value).append(1, L'\0');
}

/// Keys of the person in ~/.ssh: the files that start as a private key. Only that first line is read.
std::vector<fs::path> KeysOfPerson() {
    std::vector<fs::path> keys;
    wchar_t home[MAX_PATH] = {};
    if (!GetEnvironmentVariableW(L"USERPROFILE", home, MAX_PATH)) return keys;
    std::error_code problem;
    for (const fs::directory_entry& entry : fs::directory_iterator(fs::path(home) / ".ssh", problem)) {
        if (!entry.is_regular_file(problem) || entry.path().extension() == ".pub") continue;
        std::ifstream file(entry.path(), std::ios::binary);
        std::string first(64, '\0');
        file.read(first.data(), static_cast<std::streamsize>(first.size()));
        first.resize(static_cast<size_t>(file.gcount()));
        if (first.starts_with("-----BEGIN ") && first.contains("PRIVATE KEY-----")) keys.push_back(entry.path());
    }
    std::ranges::sort(keys);
    return keys;
}

} // namespace

/// A question of ssh, or of the person who unlocks a key first.
struct SshVault::Question {
    /// What ssh asks, as it says it.
    std::string asked;
    /// File of the key, for a passphrase that is kept.
    std::string key;
    /// Name of the program that asks.
    std::string program;
    bool isPassphrase = false;
    bool isRetry = false;
    /// The person asked for it, and nobody waits for the answer.
    bool isOwn = false;
    bool isDone = false;
    bool isSent = false;
    /// The answer to a question that is not a passphrase. Those are not kept.
    std::unique_ptr<SecretText> answer;
};

/// What the threads of the pipe and the window both use, under the mutex.
struct SshVault::Shared {
    std::mutex mutex;
    std::condition_variable changed;
    std::wstring pipe;
    std::wstring sid;
    std::string token;
    fs::path askpass;
    std::vector<fs::path> sshPrograms;
    fs::path keygen;
    /// By KeyName.
    std::map<std::string, Kept> kept;
    /// Where all the windows have what is kept, and its text as this window read or wrote it, encrypted. Without a file only
    /// this window keeps it.
    fs::path file;
    std::string sealed;
    /// Looks in a row that could not read the file.
    int unread = 0;
    /// When the file has to be written again, because something in it is over or it could not be written.
    std::optional<Clock::time_point> writeAt;
    /// The log says once that the file cannot be written.
    bool isWarned = false;
    std::deque<std::shared_ptr<Question>> questions;
    /// While ssh-keygen checks a typed passphrase: the secret that its nextaskpass carries, and the passphrase.
    std::string checkToken;
    std::unique_ptr<SecretText> checked;
    /// Lines for the log, which the window writes. Never with a passphrase.
    std::vector<std::pair<LogLevel, std::string>> notes;
    /// Open without sharing, so that nobody puts another program in the place of nextaskpass while the editor runs.
    HANDLE askpassHold = INVALID_HANDLE_VALUE;
    /// Draws the window again when a question comes, also while it is minimized.
    std::function<void()> wake;
    bool isClosed = false;

    Kept* KeptFor(const std::string& name) {
        const auto found = kept.find(name);
        return found != kept.end() && found->second.IsCurrent() ? &found->second : nullptr;
    }

    bool IsSsh(const std::wstring& parent) const {
        return std::ranges::any_of(sshPrograms, [&](const fs::path& program) { return Compared(program) == Compared(parent); });
    }

    void Drop(const std::shared_ptr<Question>& question) {
        question->isDone = true;
        std::erase(questions, question);
        changed.notify_all();
    }

    void Note(LogLevel level, std::string text) { notes.emplace_back(level, std::move(text)); }

    /// Forgets what expired, and takes what the other windows typed or locked.
    void Read() {
        bool isOver = std::erase_if(kept, [](const auto& each) { return !each.second.IsCurrent(); }) != 0;
        if (!file.empty() && Load()) isOver = true;
        if (!isOver) return;
        Note(LogLevel::Info, "An SSH passphrase expired and was forgotten. The next push asks for it again");
        writeAt = Clock::now();
    }

    /// The same, and takes what is over out of the file.
    void Tidy() {
        Read();
        if (writeAt && *writeAt <= Clock::now()) Change([] {});
    }

    /// Reads the newest, changes it and writes it, while no other window does.
    void Change(const std::function<void()>& change) {
        std::optional<FileTurn> turn;
        if (!file.empty()) turn.emplace(file, kLongestTurn); // a window that hangs does not stop the others
        Read();
        change();
        Write();
    }

private:
    /// Reads the file when it changed. Returns if something in it expired.
    bool Load() {
        std::string found = ReadFile(file);
        std::error_code problem;
        if (found.empty() && fs::status(file, problem).type() != fs::file_type::not_found) {
            if (++unread == kUnreadable) Note(LogLevel::Warning, "The file of the SSH passphrases cannot be read, so only this window keeps what is typed in it");
            return false;
        }
        unread = 0;
        if (found == sealed) return false;
        sealed = std::move(found);
        std::map<std::string, Kept> before = std::exchange(kept, {});
        changed.notify_all(); // a question about a key that is open now has its answer
        if (wake) wake();
        if (sealed.empty()) {
            if (!before.empty()) Note(LogLevel::Info, "The SSH passphrases were forgotten in another window. The next push asks for them again");
            return false;
        }
        Wiped text;
        if (!Unseal(sealed, text)) {
            Note(LogLevel::Warning, "The file of the SSH passphrases is broken, so git asks for them again");
            writeAt = Clock::now();
        }
        bool isOver = false;
        for (std::string_view rest = text.text; !rest.empty();) {
            const std::string key(TakeLine(rest));
            const int64_t typed = TimeOf(TakeLine(rest)), until = TimeOf(TakeLine(rest));
            const std::string_view passphrase = TakeLine(rest);
            if (key.empty() || passphrase.empty() || !IsInTime(typed, until)) {
                isOver = true;
                continue;
            }
            // The one that this window has already goes on, with the ssh that got it.
            if (auto known = before.extract(KeyName(key)); known && known.mapped().typed >= typed) {
                kept.insert(std::move(known));
                continue;
            }
            Kept taken{key, std::make_unique<SecretText>(passphrase), Clock::now() + std::chrono::seconds(until - Now()), typed, until, {}, true};
            if (!taken.secret->IsSafe()) continue;
            Note(LogLevel::Info, std::format("SSH key {} is unlocked until {}, from another window or from before", FileName(key), ClockText(until)));
            kept.insert_or_assign(KeyName(key), std::move(taken));
        }
        std::erase_if(before, [](const auto& each) { return each.second.isShared; });
        kept.merge(before);
        return isOver;
    }

    void Write() {
        writeAt.reset();
        if (file.empty()) return;
        std::string next, why;
        if (kept.empty()) {
            std::error_code problem;
            for (int i = 0; i < kTries; ++i) {
                fs::remove(file, problem);
                if (!problem) break;
                Sleep(kBetweenTries);
            }
            if (problem) why = "The file of the SSH passphrases could not be deleted, so other windows can still use them: " + problem.message();
        } else {
            constexpr size_t kTimes = 64; // room for the two times and the ends of line
            Wiped text;
            size_t size = 0;
            for (const auto& [name, each] : kept) size += each.key.size() + each.secret->Size() + kTimes;
            text.text.reserve(size); // it never moves to more room, which would leave a copy behind
            for (const auto& [name, each] : kept) {
                text.text += std::format("{}\n{}\n{}\n", each.key, each.typed, each.untilClock);
                each.secret->AppendTo(text);
                text.text += '\n';
            }
            next = Seal(text);
            why = next.empty() ? std::format("Windows error {}", GetLastError()) : WriteWhole(file, next);
            if (!why.empty()) why = "The file of the SSH passphrases could not be written, so only this window keeps them: " + why;
        }
        if (why.empty()) {
            sealed = std::move(next);
            for (auto& [name, each] : kept) each.isShared = true;
            isWarned = false;
            return;
        }
        if (!isWarned) Note(LogLevel::Warning, std::move(why));
        isWarned = true;
        writeAt = Clock::now() + kWritesAgain;
    }
};

namespace {

/// One more instance of the pipe, which only this user can open, and only from this computer.
HANDLE NewInstance(const std::wstring& name, const std::wstring& sid, bool isFirst) {
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (sid.empty() || !ConvertStringSecurityDescriptorToSecurityDescriptorW((L"D:P(A;;GA;;;" + sid + L")").c_str(), SDDL_REVISION_1, &descriptor, nullptr)) return INVALID_HANDLE_VALUE;
    SECURITY_ATTRIBUTES security{sizeof security, descriptor, FALSE};
    const HANDLE pipe = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | (isFirst ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0), PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                         PIPE_UNLIMITED_INSTANCES, askpass::kLongest + 1, askpass::kLongest + 1, 0, &security);
    LocalFree(descriptor);
    return pipe;
}

void Refuse(Wiped& reply, std::string_view why) { reply.text.assign(1, askpass::kRefused).append(why); }

std::string NameOf(const std::wstring& program) { return program.empty() ? std::string("A program") : PathText(fs::path(program).filename()); }

/// The answer to one question on the pipe.
void Answer(SshVault::Shared& shared, HANDLE pipe, std::string_view message, Wiped& reply) {
    const size_t cut = message.find('\n');
    if (cut == std::string_view::npos) return Refuse(reply, "the question has no secret");
    const std::string_view token = message.substr(0, cut), asked = message.substr(cut + 1);
    const Asker asker = AskerOn(pipe);
    std::unique_lock lock(shared.mutex);
    if (shared.isClosed) return Refuse(reply, "NextEditor is closing");
    const bool isCheck = !shared.checkToken.empty() && IsSame(token, shared.checkToken);
    if (!isCheck && !IsSame(token, shared.token)) {
        shared.Note(LogLevel::Warning, NameOf(asker.parent) + " asked for an SSH passphrase with a wrong secret, and was refused");
        return Refuse(reply, "the secret is wrong");
    }
    if (asker.program.empty() || Compared(asker.program) != Compared(shared.askpass)) {
        shared.Note(LogLevel::Warning, NameOf(asker.program) + " asked for an SSH passphrase in the place of nextaskpass, and was refused");
        return Refuse(reply, "only nextaskpass.exe of this editor asks");
    }
    if (isCheck) {
        if (Compared(asker.parent) != Compared(shared.keygen) || !shared.checked) return Refuse(reply, "this secret only checks a passphrase");
        reply.text.assign(1, askpass::kAnswered);
        return shared.checked->AppendTo(reply);
    }

    if (!shared.IsSsh(asker.parent)) {
        shared.Note(LogLevel::Warning, NameOf(asker.parent) + " asked for an SSH passphrase and was refused, because it is not the ssh of Git or of Windows");
        return Refuse(reply, "only the ssh of Git or of Windows gets an answer");
    }

    const Asked parsed = Parse(asked);
    const bool isKept = parsed.isPassphrase && Compared(fs::path(asker.parent).filename()) == L"ssh.exe";
    const std::string name = KeyName(parsed.key);
    bool isRetry = parsed.isRetry;
    shared.Read(); // another window may have locked the key a moment ago
    if (Kept* kept = isKept ? shared.KeptFor(name) : nullptr; kept && (isRetry || kept->given.contains(asker.first))) {
        shared.Note(LogLevel::Warning, std::format("The passphrase of {} did not open the key and was forgotten", FileName(kept->key)));
        shared.Change([&] { shared.kept.erase(name); });
        isRetry = true;
    }
    const auto give = [&](Kept& kept) {
        kept.given.insert(asker.first);
        shared.Note(LogLevel::Info, std::format("The passphrase of {} went to {}", FileName(kept.key), NameOf(asker.parent)));
        reply.text.assign(1, askpass::kAnswered);
        kept.secret->AppendTo(reply);
    };
    if (Kept* kept = isKept ? shared.KeptFor(name) : nullptr) return give(*kept);

    const auto question = std::make_shared<SshVault::Question>();
    question->asked = asked;
    question->program = NameOf(asker.parent);
    question->isPassphrase = isKept;
    question->isRetry = isRetry;
    if (isKept) question->key = parsed.key;
    shared.questions.push_back(question);
    if (shared.wake) shared.wake();
    const Clock::time_point giveUp = Clock::now() + kLongestQuestion;
    bool isAnswered = false, isThere = true;
    while (!isAnswered && isThere && Clock::now() < giveUp) {
        isAnswered = shared.changed.wait_for(lock, kLooksAgain, [&] { return question->isDone || shared.isClosed || (isKept && shared.KeptFor(name)); });
        isThere = PeekNamedPipe(pipe, nullptr, 0, nullptr, nullptr, nullptr) != FALSE; // a push that was stopped takes its question away
    }
    shared.Drop(question);
    if (!isThere) return Refuse(reply, "the program that asked ended");
    if (shared.isClosed) return Refuse(reply, "NextEditor is closing");
    if (Kept* kept = isKept ? shared.KeptFor(name) : nullptr) return give(*kept);
    if (!isAnswered) return Refuse(reply, "nobody answered in NextEditor");
    if (!question->isSent) return Refuse(reply, "the person did not answer");
    if (!question->answer) return Refuse(reply, "the passphrase was not kept");
    reply.text.assign(1, askpass::kAnswered);
    question->answer->AppendTo(reply);
}

void Serve(const std::shared_ptr<SshVault::Shared>& shared, HANDLE pipe) {
    Wiped message, reply;
    message.text.assign(askpass::kLongest, '\0');
    reply.text.reserve(askpass::kLongest + 1); // the answer never moves to more room, which would leave a copy behind
    DWORD read = 0;
    if (::ReadFile(pipe, message.text.data(), askpass::kLongest, &read, nullptr)) Answer(*shared, pipe, std::string_view(message.text.data(), read), reply);
    else Refuse(reply, "the question is too long");
    DWORD written = 0;
    WriteFile(pipe, reply.text.data(), static_cast<DWORD>(reply.text.size()), &written, nullptr);
    FlushFileBuffers(pipe);
    DisconnectNamedPipe(pipe);
    CloseHandle(pipe);
}

void Listen(const std::shared_ptr<SshVault::Shared>& shared, HANDLE pipe) {
    for (;; pipe = NewInstance(shared->pipe, shared->sid, false)) {
        if (pipe == INVALID_HANDLE_VALUE) {
            const std::scoped_lock lock(shared->mutex);
            return shared->Note(LogLevel::Error, std::format("The pipe for SSH passphrases stopped, Windows error {}", GetLastError()));
        }
        const bool isConnected = ConnectNamedPipe(pipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED;
        bool isClosed = false;
        {
            const std::scoped_lock lock(shared->mutex);
            isClosed = shared->isClosed;
        }
        if (isClosed) return void(CloseHandle(pipe));
        if (!isConnected) {
            CloseHandle(pipe);
            continue;
        }
        std::thread(Serve, shared, pipe).detach();
    }
}

/// Forgets what expired and follows the other windows, on a thread of its own: a minimized window draws nothing.
void Follow(const std::shared_ptr<SshVault::Shared>& shared) {
    std::unique_lock lock(shared->mutex);
    while (!shared->isClosed) {
        shared->Tidy();
        shared->changed.wait_for(lock, kLooksAtFile);
    }
}

} // namespace

SshVault::SshVault() : m_shared(std::make_shared<Shared>()) {}

SshVault::~SshVault() {
    std::wstring pipe;
    {
        const std::scoped_lock lock(m_shared->mutex);
        m_shared->isClosed = true;
        m_shared->wake = nullptr;
        m_shared->kept.clear();
        m_shared->checked.reset();
        for (const auto& question : m_shared->questions) question->answer.reset();
        m_shared->changed.notify_all();
        pipe = m_shared->pipe;
        if (m_shared->askpassHold != INVALID_HANDLE_VALUE) CloseHandle(m_shared->askpassHold), m_shared->askpassHold = INVALID_HANDLE_VALUE;
    }
    if (m_typed) SecureZeroMemory(m_typed->data(), m_typed->size());
    // The thread of the pipe waits for somebody to come. This is the last one.
    if (const HANDLE wake = pipe.empty() ? INVALID_HANDLE_VALUE : CreateFileW(pipe.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr); wake != INVALID_HANDLE_VALUE) CloseHandle(wake);
}

void SshVault::Open(App& app) {
    constexpr const wchar_t* kVariables[] = {L"SSH_ASKPASS", L"SSH_ASKPASS_REQUIRE", askpass::kPipeVariable, askpass::kTokenVariable};
    Shared& shared = *m_shared;
    const fs::path program = OwnProgram().parent_path() / askpass::kProgram;
    const auto fail = [&](const std::string& why) {
        for (const wchar_t* name : kVariables) SetEnvironmentVariableW(name, nullptr); // nor those of an editor that started this one
        app.Log(LogLevel::Warning, kSource, "Passphrases of SSH keys are not kept: " + why);
    };
    shared.askpassHold = CreateFileW(program.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (shared.askpassHold == INVALID_HANDLE_VALUE) return fail(PathText(program) + " is missing");
    shared.askpass = program;
    shared.sshPrograms = SshPrograms();
    shared.keygen = KeygenOf(shared.sshPrograms);
    shared.sid = UserSid();
    shared.token = RandomHex(32);
    shared.pipe = std::format(L"\\\\.\\pipe\\nexteditor-ssh-{}-{}", OwnId(), Wide(RandomHex(8)));
    const HANDLE first = NewInstance(shared.pipe, shared.sid, true);
    if (first == INVALID_HANDLE_VALUE) {
        shared.pipe.clear();
        return fail(std::format("Windows error {}", GetLastError()));
    }
    shared.wake = [&host = app.host] { host.Wake(); };
    shared.file = KeptFile();
    if (!shared.file.empty()) RemoveUnfinished(shared.file);
    shared.Tidy(); // the first program that starts finds what was typed before the restart
    std::thread(Listen, m_shared, first).detach();
    std::thread(Follow, m_shared).detach();
    // The ssh of Git takes a path of Windows with "/" as it is.
    SetEnvironmentVariableW(L"SSH_ASKPASS", program.generic_wstring().c_str());
    SetEnvironmentVariableW(L"SSH_ASKPASS_REQUIRE", L"force");
    SetEnvironmentVariableW(askpass::kPipeVariable, shared.pipe.c_str());
    SetEnvironmentVariableW(askpass::kTokenVariable, Wide(shared.token).c_str());
    if (shared.sshPrograms.empty()) app.Log(LogLevel::Warning, kSource, "No ssh of Git or of Windows was found, so every SSH passphrase is asked each time");
}

bool SshVault::IsOpen() const {
    const std::scoped_lock lock(m_shared->mutex);
    return !m_shared->pipe.empty();
}

void SshVault::Update(App& app) {
    std::vector<std::pair<LogLevel, std::string>> notes;
    {
        const std::scoped_lock lock(m_shared->mutex);
        notes.swap(m_shared->notes);
    }
    for (auto& [level, text] : notes) app.Log(level, kSource, std::move(text));
}

bool SshVault::IsUnlocked() const { return Expires() != 0; }

int64_t SshVault::Expires() const {
    const std::scoped_lock lock(m_shared->mutex);
    int64_t last = 0;
    for (const auto& [name, kept] : m_shared->kept)
        if (kept.IsCurrent()) last = std::max(last, kept.untilClock);
    return last;
}

bool SshVault::IsAsking() const {
    if (m_question) return true;
    const std::scoped_lock lock(m_shared->mutex);
    return !m_shared->questions.empty();
}

std::string SshVault::State() const {
    const std::scoped_lock lock(m_shared->mutex);
    const auto kept = std::ranges::count_if(m_shared->kept, [](const auto& each) { return each.second.IsCurrent(); });
    const std::string question = m_question ? m_question->program + ": " + m_question->asked : "";
    return std::format("\"sshKept\":{},\"sshAsks\":{},\"sshQuestion\":{},\"sshEnded\":{},\"sshProblem\":{}", kept, m_question != nullptr || !m_shared->questions.empty(), Quoted(question),
                       m_question && m_question->isDone, Quoted(m_question ? m_problem : ""));
}

void SshVault::AskToUnlock() {
    m_keys = KeysOfPerson();
    const auto named = [&](const char* name) { return std::ranges::find_if(m_keys, [&](const fs::path& key) { return key.filename() == name; }); };
    const auto chosen = named("id_ed25519") != m_keys.end() ? named("id_ed25519") : named("id_rsa") != m_keys.end() ? named("id_rsa") : m_keys.begin();
    m_chosen = static_cast<size_t>(chosen - m_keys.begin());
    const auto question = std::make_shared<Question>();
    question->isPassphrase = question->isOwn = true;
    const std::scoped_lock lock(m_shared->mutex);
    if (std::ranges::none_of(m_shared->questions, &Question::isOwn)) m_shared->questions.push_back(question);
}

void SshVault::Lock(App& app) {
    {
        const std::scoped_lock lock(m_shared->mutex);
        m_shared->Change([&] { m_shared->kept.clear(); });
    }
    app.Log(LogLevel::Info, kSource, "SSH keys locked. The next push asks for the passphrase again");
}

void SshVault::DrawQuestion(App& app) {
    constexpr const char* kTitle = "SSH key";
    if (!m_question) {
        const std::scoped_lock lock(m_shared->mutex);
        if (m_shared->questions.empty()) return;
        m_question = m_shared->questions.front();
        m_typed = std::make_unique<Typed>();
        m_typed->fill('\0');
        ClearInCrash(0, m_typed->data(), m_typed->size());
        if (!m_question->isOwn) app.host.CallPerson();
        m_problem.clear();
        m_takesFocus = true;
    }
    Question& question = *m_question;
    if (question.isOwn) {
        if (m_chosen < m_keys.size()) question.key = PathText(m_keys[m_chosen]);
        else m_problem = "There is no private key in .ssh of your user folder";
    }
    if (!ImGui::IsPopupOpen(kTitle)) ImGui::OpenPopup(kTitle);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({Px(520), 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kDialogMargin)));
    bool closes = false, isLate = false;
    if (ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) {
        {
            const std::scoped_lock lock(m_shared->mutex);
            // The program that asked ended, nobody answered in time, or the key was unlocked for another question.
            isLate = question.isDone || (!question.isOwn && question.isPassphrase && m_shared->KeptFor(KeyName(question.key)));
        }
        // With something typed the box stays, or the rest of a passphrase would go to what is behind it: a message or a file.
        closes = isLate && !m_checking.IsWorking() && m_typed->front() == '\0';
        if (const std::optional<bool> opens = m_checking.Take()) {
            if (*opens) Answer(true), closes = true;
            else {
                m_problem = "Wrong passphrase. Try again";
                SecureZeroMemory(m_typed->data(), m_typed->size());
                WipeField(m_field);
                m_takesFocus = true;
            }
        }
        const bool isChecking = m_checking.IsWorking();
        if (question.isPassphrase) {
            ImGui::TextWrapped("%s", question.isOwn ? "Unlock an SSH key for git push, pull and fetch" : (question.program + " needs the passphrase of the SSH key").c_str());
            if (question.isOwn && m_keys.size() > 1) {
                ImGui::SetNextItemWidth(-1);
                if (BeginSelect("##ssh-key", question.key.c_str())) {
                    for (size_t i = 0; i < m_keys.size(); ++i)
                        if (ImGui::Selectable(PathText(m_keys[i]).c_str(), i == m_chosen)) m_chosen = i;
                    ImGui::EndCombo();
                }
            } else Muted(question.key.c_str());
        } else {
            ImGui::TextWrapped("%s asks:", question.program.c_str());
            ImGui::TextWrapped("%s", question.asked.c_str());
        }
        if (question.isRetry && m_problem.empty()) m_problem = "The passphrase did not open the key. Type it again";
        if (!m_problem.empty()) Tinted(m_problem.c_str(), color::kGold);
        ImGui::Spacing();
        const bool isHidden = !question.asked.contains("(yes/no"); // only the question about an unknown server has no secret for an answer
        if (m_takesFocus) ImGui::SetKeyboardFocusHere(), m_takesFocus = false;
        ImGui::SetNextItemWidth(-1);
        ImGui::BeginDisabled(isChecking);
        const ImGuiInputTextFlags flags = ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_NoUndoRedo | (isHidden ? ImGuiInputTextFlags_Password : 0);
        const bool isEntered = ImGui::InputText("##ssh-answer", m_typed->data(), m_typed->size(), flags);
        m_field = ImGui::GetItemID();
        if (const ImGuiInputTextState& state = GImGui->InputTextState; state.ID == m_field) ClearInCrash(1, state.TextA.Data, static_cast<size_t>(state.TextA.Capacity));
        ImGui::EndDisabled();
        if (question.isPassphrase) {
            const float hours = GetSettings().Number("ssh.unlock-hours");
            const std::string kept = hours >= 1 ? std::format("{:g} hours", hours) : std::format("{:g} minutes", hours * 60);
            Muted(std::format("Kept for {} in every window, also after a restart, or until Lock SSH Key.", kept).c_str());
        }
        if (isChecking) Muted("Checking the passphrase...");
        else if (isLate) Muted(question.isPassphrase ? "What asked for it ended. Unlock keeps it for the next push" : "What asked for it ended");
        ImGui::Spacing();
        ImGui::BeginDisabled(isChecking);
        const bool isSent = TextButton(question.isPassphrase ? icon::kLockKeyholeOpen : icon::kCheck, question.isPassphrase ? "Unlock" : "Send", true) || (isEntered && !isChecking);
        ImGui::EndDisabled();
        ImGui::SameLine();
        const bool isCancelled = TextButton(icon::kX, "Cancel") || (ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_Escape, false)); // also while the field has the keys
        if (!closes && isCancelled) Answer(false), closes = true;
        else if (!closes && isSent) closes = Send();
        if (closes) WipeField(m_field), ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    if (closes) Finish();
}

bool SshVault::Send() {
    Question& question = *m_question;
    const std::string_view typed(m_typed->data());
    if (question.isPassphrase && question.key.empty()) return false;
    if (question.isPassphrase && typed.empty()) return m_problem = "Type the passphrase", m_takesFocus = true, false;
    const fs::path file = KeyFile(question.key);
    std::error_code problem;
    if (!question.isPassphrase || m_shared->keygen.empty() || !file.is_absolute() || !fs::is_regular_file(file, problem)) return Answer(true), true;
    // ssh-keygen opens the key with it, through nextaskpass and a secret of its own, before it is kept.
    const std::string token = RandomHex(32);
    {
        const std::scoped_lock lock(m_shared->mutex);
        m_shared->checkToken = token;
        m_shared->checked = std::make_unique<SecretText>(typed);
    }
    m_problem.clear();
    m_checking.Start([shared = m_shared, file, token] {
        const ProgramResult result = RunProgram(shared->keygen, {"-y", "-f", PathText(file)}, {}, {}, VariablesWith(askpass::kTokenVariable, Wide(token)));
        const std::scoped_lock lock(shared->mutex);
        if (shared->checkToken == token) shared->checkToken.clear(), shared->checked.reset();
        return result.code == 0;
    });
    return false;
}

void SshVault::Answer(bool isSent) {
    Question& question = *m_question;
    const std::string_view typed(m_typed->data());
    const std::scoped_lock lock(m_shared->mutex);
    question.isDone = true;
    question.isSent = isSent;
    if (isSent && question.isPassphrase) {
        const float hours = std::clamp(GetSettings().Number("ssh.unlock-hours"), 0.001f, 24.0f);
        const int64_t seconds = std::max<int64_t>(static_cast<int64_t>(hours * 3600), 1), now = Now();
        Kept kept{question.key, std::make_unique<SecretText>(typed), Clock::now() + std::chrono::seconds(seconds), now, now + seconds, {}, false};
        if (!kept.secret->IsSafe()) m_shared->Note(LogLevel::Error, "Windows could not protect the passphrase in memory, so it was not kept");
        else {
            m_shared->Note(LogLevel::Info, std::format("SSH key {} unlocked until {}", FileName(question.key), ClockText(kept.untilClock)));
            m_shared->Change([&] { m_shared->kept.insert_or_assign(KeyName(question.key), std::move(kept)); });
        }
    } else if (isSent) question.answer = std::make_unique<SecretText>(typed);
    m_shared->Drop(m_question);
}

void SshVault::Finish() {
    ClearInCrash(0, nullptr, 0);
    if (m_typed) SecureZeroMemory(m_typed->data(), m_typed->size());
    m_typed.reset();
    if (m_checking.IsWorking()) {
        m_checking.Drop();
        const std::scoped_lock lock(m_shared->mutex);
        m_shared->checkToken.clear();
        m_shared->checked.reset();
    }
    m_question.reset();
    m_problem.clear();
}

} // namespace next
