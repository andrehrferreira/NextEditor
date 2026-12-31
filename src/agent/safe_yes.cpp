#include "agent/safe_yes.h"
#include "platform/files.h"
#include "platform/key_files.h"
#include <algorithm>
#include <cctype>
#include <optional>
#include <ranges>
#include <string_view>

namespace next {
namespace {

std::string TextOf(const Json& object, const char* key) {
    const auto found = object.find(key);
    return found != object.end() && found->is_string() ? found->get<std::string>() : "";
}

namespace fs = std::filesystem;
using Names = std::vector<std::string_view>;

std::string Lower(std::string_view text) {
    std::string lower(text);
    std::ranges::transform(lower, lower.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    return lower;
}

bool Has(const Names& names, std::string_view name) { return std::ranges::contains(names, name); }

bool HasOnly(std::string_view text, std::string_view others) {
    return !text.empty() && std::ranges::all_of(text, [&](unsigned char letter) { return std::isalnum(letter) || others.contains(static_cast<char>(letter)); });
}

// ─── Files ──────────────────────────────────────────────────────────────────

struct Place {
    bool isInside = false, isRoot = false;
    /// A key, .git or the settings of agents.
    bool isKey = false, isProtected = false;
};

bool IsProtected(const fs::path& relative) {
    static const Names folders = {".git", ".claude", ".nexteditor", ".rulebook", ".grok", ".kimi", ".kimi-code", ".codex", ".agents", ".gemini", ".opencode", ".cursor", ".vscode", ".idea", ".husky", ".githooks"};
    static const Names files = {".mcp.json", ".claude.json", "opencode.json", "opencode.jsonc", ".gitmodules", ".gitconfig", ".ripgreprc"};
    bool isFirst = true;
    for (const fs::path& each : relative) {
        const std::string name = Lower(PathText(each));
        if (Has(folders, name) || Has(files, name) || (isFirst && name == "hooks")) return true;
        isFirst = false;
    }
    return false;
}

/// Where a path of an agent truly leads, through links and short names.
Place PlaceOf(const fs::path& folder, const fs::path& from, std::string text) {
    Place place;
    if (text.starts_with("file:") || text.starts_with('~') || text.find_first_of("\r\n\t*?\"<>|") != std::string::npos) return place;
    if (text.size() > 2 && text[0] == '/' && std::isalpha(static_cast<unsigned char>(text[1])) && text[2] == '/')
        if (const std::string drive = std::string(1, text[1]) + ":" + text.substr(2); PathFrom(drive).is_absolute()) text = drive; // of Git Bash, and a plain folder where there are no drives
    if (const size_t colon = text.rfind(':'); colon != std::string::npos && (colon != 1 || text.size() < 3 || (text[2] != '/' && text[2] != '\\') || !PathFrom(text).is_absolute())) return place; // a stream of a file, or a drive of PowerShell such as "env:"
    std::error_code problem;
    const fs::path root = fs::weakly_canonical(folder, problem);
    if (problem || root.empty()) return place;
    const fs::path file = fs::weakly_canonical(from / PathFrom(text), problem);
    if (problem) return place;
    const auto isSame = [](const fs::path& one, const fs::path& two) { return Lower(PathText(one)) == Lower(PathText(two)); };
    const auto [ofRoot, rest] = std::mismatch(root.begin(), root.end(), file.begin(), file.end(), isSame);
    if (ofRoot != root.end() && !ofRoot->empty()) return place;
    fs::path relative;
    for (auto part = rest; part != file.end(); ++part) {
        const std::string name = PathText(*part);
        if (name.ends_with('.') || name.ends_with(' ')) return place; // Windows takes these letters away
        relative /= *part;
    }
    place.isInside = true, place.isRoot = relative.empty();
    place.isKey = IsKeyFile(PathText(relative)) || IsKeyFile(text) || IsKeyFile("/" + PathText(relative) + "/");
    place.isProtected = IsProtected(relative);
    return place;
}

bool CanRead(const Place& place) { return place.isInside && !place.isKey; }
bool CanChange(const Place& place) { return CanRead(place) && !place.isProtected && !place.isRoot; }

/// The paths in the input of a tool. False when a value that should be one is something else.
bool TakePaths(const Json& input, std::vector<std::string>& paths) {
    if (input.is_array()) return std::ranges::all_of(input, [&](const Json& each) { return !each.is_structured() || TakePaths(each, paths); });
    if (!input.is_object()) return true;
    for (const auto& [field, value] : input.items()) {
        const std::string name = Lower(field);
        const auto says = [&](std::initializer_list<std::string_view> words) { return std::ranges::any_of(words, [&](std::string_view word) { return name.contains(word); }); };
        const bool isPath = says({"path", "file", "dir", "folder", "target", "dest", "source", "cwd", "uri"}) && !says({"text", "content", "string", "type", "pattern", "glob", "code", "count", "limit", "with_matches"});
        if (value.is_string() && isPath) paths.push_back(value.get<std::string>());
        else if (value.is_array() && isPath && std::ranges::any_of(value, &Json::is_string)) {
            for (const Json& each : value)
                if (each.is_string()) paths.push_back(each.get<std::string>());
                else return false;
        } else if (value.is_structured() && !TakePaths(value, paths)) return false;
    }
    return true;
}

// ─── Commands ───────────────────────────────────────────────────────────────

struct Word {
    /// As PowerShell reads it, and as Bash does, which takes a backslash away.
    std::string text, bare;
    bool isQuoted = false;
};

struct Part {
    std::vector<Word> words;
    std::vector<Word> writes, reads; ///< the files of ">" and "<"
};

/// The simple commands of a line, or nothing when Bash and PowerShell could read it in two ways, or a value is only known when it runs.
std::optional<std::vector<Part>> PartsOf(const std::string& line) {
    std::vector<Part> parts(1);
    Word word;
    bool hasWord = false;
    char redirect = 0;
    const auto end = [&] {
        if (!hasWord) return true;
        std::vector<Word>& to = redirect == '>' ? parts.back().writes : redirect == '<' ? parts.back().reads : parts.back().words;
        to.push_back(std::exchange(word, {}));
        hasWord = false, redirect = 0;
        return true;
    };
    for (size_t at = 0; at < line.size(); ++at) {
        const char letter = line[at], next = at + 1 < line.size() ? line[at + 1] : '\0';
        if (static_cast<unsigned char>(letter) >= 0x80 && letter == '\xE2') return std::nullopt; // PowerShell takes the quotes of a text program for its own
        if (letter == '\'' || letter == '"') {
            const size_t close = line.find(letter, at + 1);
            if (close == std::string::npos) return std::nullopt;
            const std::string inside = line.substr(at + 1, close - at - 1); // the shell called cmd does not know the quote '
            if (inside.contains('\xE2') || (letter == '\'' && inside.find_first_of("&|<>\n") != std::string::npos) || inside.ends_with('\\') || (letter == '"' && inside.find_first_of("$`!") != std::string::npos)) return std::nullopt;
            if (close + 1 < line.size() && line[close + 1] == letter) return std::nullopt; // two quotes are one letter in PowerShell, and nothing in Bash
            word.text += inside, word.bare += inside, word.isQuoted = hasWord = true;
            at = close;
        } else if (letter == ' ' || letter == '\t' || letter == '\r') end();
        else if (letter == '>' || letter == '<') {
            if (letter == '<' && (next == '<' || next == '(' || next == '&')) return std::nullopt;
            if (hasWord && (word.text == "1" || word.text == "2" || word.text == "*")) word = {}, hasWord = false; // the number of the stream
            end();
            if (redirect) return std::nullopt;
            if (next == '>') ++at;
            if (at + 1 < line.size() && line[at + 1] == '&') { // to the other stream
                if (at + 2 >= line.size() || (line[at + 2] != '1' && line[at + 2] != '2')) return std::nullopt;
                at += 2;
                if (at + 1 < line.size() && !std::string_view(" ;|&\n\r").contains(line[at + 1])) return std::nullopt;
            } else redirect = letter;
        } else if (letter == ';' || letter == '|' || letter == '&' || letter == '\n') {
            end();
            if (redirect) return std::nullopt;
            parts.emplace_back();
        } else if (redirect && letter == '$' && line.substr(at, 5) == "$null" && (at + 5 == line.size() || !std::isalnum(static_cast<unsigned char>(line[at + 5])))) {
            word.text = word.bare = "nul", hasWord = true, at += 4;
        } else if (std::string_view("$`(){}^!").contains(letter) || static_cast<unsigned char>(letter) < 0x20) return std::nullopt;
        else {
            if (letter == '\\' && !std::isalnum(static_cast<unsigned char>(next)) && next != '_' && next != '-' && next != '.' && next != '\\' && next != '@') return std::nullopt;
            word.text += letter, hasWord = true;
            if (letter != '\\') word.bare += letter;
        }
    }
    end();
    if (redirect) return std::nullopt;
    std::erase_if(parts, [](const Part& part) { return part.words.empty() && part.writes.empty() && part.reads.empty(); });
    return parts;
}

/// Those that are never answered by the editor: they reach out of the folder, start something else that is not read here, or tell keys.
const Names kAsks = {
    // another shell or program
    "sudo", "doas", "gsudo", "su", "runas", "psexec", "env", "xargs", "nohup", "exec", "eval", "source", ".", "command", "builtin", "alias", "doskey", "trap", "time", "timeout", "nice", "watch", "parallel", "start", "saps", "iex", "icm", "foreach", "%", "?", "forfiles", "busybox", "wsl",
    "script", "expect", "explorer", "mshta", "rundll32", "cscript", "wscript", "hh", "installutil", "at", "batch", "npx", "bunx", "pnpx", "uvx", "pipx", "docker", "docker-compose", "podman", "vagrant", "kubectl", "helm", "awk", "gawk", "ssh", "plink",
    // the system
    "reg", "regedit", "regsvr32", "regini", "setx", "sc", "net", "net1", "netsh", "schtasks", "crontab", "systemctl", "systemd-run", "service", "launchctl", "diskpart", "format", "mkfs", "fdisk", "mount", "umount", "mountvol", "subst", "bcdedit", "bootrec", "vssadmin", "wbadmin", "wmic",
    "fsutil", "cipher", "dism", "sfc", "pnputil", "powercfg", "secedit", "auditpol", "wevtutil", "manage-bde", "shutdown", "reboot", "halt", "poweroff", "logoff", "taskkill", "tskill", "pskill", "kill", "spps", "pkill", "killall", "chmod", "chown", "chgrp", "icacls", "cacls", "takeown", "attrib", "dd", "sysctl",
    // files, in ways that are not followed here
    "ln", "mklink", "junction", "robocopy", "xcopy", "rsync", "shred", "sdelete", "truncate", "unlink", "install", "cpio", "gpg", "openssl",
    // to others and from others
    "scp", "sftp", "ftp", "tftp", "nc", "ncat", "netcat", "socat", "telnet", "rclone", "bitsadmin", "certutil", "certreq", "iwr", "irm", "aria2c", "mail", "sendmail", "aws", "az", "gcloud", "gsutil", "azcopy", "vercel", "netlify", "firebase", "wrangler", "flyctl", "fly", "heroku", "railway", "terraform", "pulumi", "ansible",
    "ansible-playbook", "twine", "psql", "mysql", "mongo", "mongosh", "redis-cli", "sqlcmd", "sqlite3",
    // programs for the whole computer
    "winget", "choco", "scoop", "msiexec", "apt", "apt-get", "dnf", "yum", "pacman", "brew", "snap", "gem", "corepack", "nvm", "rustup", "code", "cursor", "claude", "grok", "kimi", "codex", "gemini", "opencode",
    // keys
    "printenv", "set", "export", "declare", "typeset", "cmdkey", "security", "op", "vault", "pass", "ssh-add", "ssh-agent", "ssh-keygen", "ssh-keyscan"};

/// The commands of PowerShell that only look or write into a file that is named.
const Names kCmdlets = {"get-content", "get-childitem", "get-item", "get-location", "get-date", "get-filehash", "get-process", "get-command", "get-member", "get-help", "select-string", "select-object", "sort-object", "group-object", "measure-object", "compare-object", "format-table", "format-list", "format-wide", "out-string",
                        "out-null", "out-host", "test-path", "resolve-path", "join-path", "split-path", "convertto-json", "convertfrom-json", "write-output", "write-host", "write-error", "set-location", "set-content", "add-content", "clear-content", "out-file", "tee-object", "new-item", "copy-item", "move-item", "remove-item", "rename-item"};
const Names kVerbs = {"get", "select", "sort", "group", "measure", "compare", "format", "out", "test", "resolve", "join", "split", "convertto", "convertfrom", "write", "set", "add", "clear", "tee", "new", "copy", "move", "remove", "rename", "stop", "start", "restart", "suspend", "resume", "register", "unregister", "enable", "disable",
                      "invoke", "install", "uninstall", "update", "send", "receive", "mount", "dismount", "initialize", "import", "export", "publish", "save", "grant", "revoke", "reset", "enter", "connect", "debug", "use", "unblock", "protect", "unprotect", "push", "pop", "expand", "compress", "where", "foreach", "wait", "read", "trace", "show", "complete", "checkpoint", "restore", "repair", "optimize", "limit", "exit", "disconnect", "block", "deny", "lock", "unlock", "approve", "confirm", "assert", "backup", "find", "hide", "open", "close", "redo", "undo", "request", "skip", "step", "switch", "sync", "watch", "edit", "merge", "ping"};

const Names kDeletes = {"rm", "del", "erase", "rd", "rmdir", "ri", "remove-item"};
/// Every word of these that is no option is a file that changes.
const Names kWrites = {"mv", "move", "mi", "move-item", "ren", "rename", "rni", "rename-item", "cp", "copy", "cpi", "copy-item", "mkdir", "md", "touch", "tee", "tee-object", "new-item", "ni"};
/// These have a text among their words, so the file has to be the first one or to stand after its option.
const Names kWritesText = {"set-content", "add-content", "ac", "clear-content", "clc", "out-file"};
const Names kShells = {"bash", "sh", "zsh", "dash", "ksh", "fish", "powershell", "pwsh", "cmd"};
const Names kLanguages = {"python", "python3", "py", "node", "deno", "bun"};
const Names kReaders = {"cat", "type", "gc", "get-content", "head", "tail", "less", "more", "ls", "dir", "gci", "get-childitem", "tree", "grep", "rg", "findstr", "select-string", "sls", "find", "fd", "wc", "file", "stat", "diff", "fc", "cmp", "test-path", "get-item", "gi", "resolve-path", "sed", "jq", "bat", "nl", "du", "realpath", "echo", "sort", "uniq"};

/// The rest of what is known here. A program that is in no list is for the person.
const Names kKnown = {"true", "false", "test", "pwd", "date", "whoami", "hostname", "which", "where", "basename", "dirname", "cut", "tr", "tac", "column", "md5sum", "sha1sum", "sha256sum", "seq", "sleep", "printf", "clear", "cls", "uname", "select", "measure", "ft", "fl", "pytest", "ruff", "mypy", "black", "isort", "flake8", "pylint",
                      "pyright", "tsc", "eslint", "prettier", "jest", "vitest", "mocha", "biome", "clang", "clang++", "clang-format", "clang-tidy", "gcc", "g++", "cc", "c++", "rustc", "rustfmt", "gofmt", "javac", "ctest"};
const Names kRunners = {"npm", "pnpm", "yarn", "uv", "poetry", "cargo", "go", "dotnet", "make", "nmake", "just", "task", "gradle", "gradlew", "mvn", "mvnw", "ninja", "cmake", "composer", "hatch", "msbuild", "zig"};

/// A glob brings hidden files into a search of ripgrep, so only one that ends as a file of code is safe, or one that takes files away.
bool IsGlobSafe(const std::string& glob) {
    if (glob.starts_with('!')) return true;
    static const Names code = {"c", "cc", "cpp", "cxx", "h", "hh", "hpp", "cs", "java", "kt", "swift", "go", "rs", "zig", "py", "pyi", "rb", "php", "lua", "js", "jsx", "mjs", "cjs", "ts", "tsx", "vue", "svelte", "css", "scss", "html", "md", "txt", "sql", "glsl", "hlsl", "cmake"};
    const size_t point = glob.rfind('.');
    if (point == std::string::npos || glob.starts_with('.') || glob.contains("/.") || glob.contains("..") || glob.contains(':') || glob.contains('\\') || glob.starts_with('/') || !HasOnly(glob.substr(0, point), "_-*/.")) return false;
    std::string ends = Lower(glob.substr(point + 1));
    if (ends.starts_with('{') && ends.ends_with('}')) ends = ends.substr(1, ends.size() - 2);
    return std::ranges::all_of(ends | std::views::split(','), [](const auto& end) { return Has(code, std::string_view(end.begin(), end.end())); });
}

/// If cmd would put the value of a variable there.
bool HasVariable(const std::string& text) {
    for (size_t at = text.find('%'); at != std::string::npos; at = text.find('%', at + 1))
        if (const size_t close = text.find('%', at + 1); close != std::string::npos && HasOnly(text.substr(at + 1, close - at - 1), "_()")) return true;
    return false;
}

/// If a folder has a file for keys, or more in it than is worth to look at.
bool MayHoldKeys(const fs::path& folder) {
    std::error_code problem;
    if (!fs::is_directory(folder, problem)) return false;
    int left = 2000;
    for (fs::recursive_directory_iterator each(folder, problem), end; !problem && each != end; each.increment(problem))
        if (--left == 0 || IsKeyFile(PathText(each->path())) || each->is_symlink(problem)) return true;
    return static_cast<bool>(problem);
}

struct Judge {
    const fs::path& folder;
    /// Every place where the shell can be now: a "cd" can fail, and then the rest runs where it was.
    std::vector<fs::path> places;
    int depth = 0;

    template <class Test> bool All(const std::string& path, Test test) const {
        return std::ranges::all_of(places, [&](const fs::path& from) { return test(PlaceOf(folder, from, path)); });
    }
    bool Changes(const Word& word) const { return All(word.text, CanChange) && !word.text.contains(','); }

    static bool IsNowhere(const Word& word) { const std::string name = Lower(word.text); return name == "/dev/null" || name == "nul"; }

    /// A word that names something outside, a key, or a wildcard that could be one.
    bool IsWordFine(const Word& word, bool isReader) const {
        const std::string& text = word.text;
        if (text.starts_with('~') || text.starts_with('@') || text.starts_with("\\\\") || text.starts_with("//") || HasVariable(text) || Lower(text).contains("env:")) return false;
        if (text.starts_with("http://") || text.starts_with("https://")) return true;
        std::vector<std::string> looks{text};
        if (text.starts_with('-') && text.size() > 2) looks.push_back(text.substr(2)); // "-o../x"
        for (const char mark : {'=', ':', ','})
            for (size_t at = text.find(mark); at != std::string::npos; at = text.find(mark, at + 1))
                if (mark != ':' || at != 1) looks.push_back(text.substr(at + 1)), looks.push_back(text.substr(0, at));
        for (const std::string& part : looks) {
            if (part.empty()) continue;
            if (part.contains('~') && part.starts_with('~')) return false;
            const size_t star = part.find_first_of("*?[");
            const std::string known = part.substr(0, star);
            if (star != std::string::npos && !word.isQuoted) {
                const std::string last = known.substr(known.find_last_of("/\\") + 1);
                if (last.starts_with('.') || part.substr(star).contains("..") || (last.empty() && isReader && !part.substr(star).contains('.'))) return false; // ".e*" is a key too, and so is "*"
            }
            if (IsKeyFile(part) || IsKeyFile(part + "/")) return false;
            const bool isAbsolute = (known.size() > 1 && known[1] == ':' && std::isalpha(static_cast<unsigned char>(known[0]))) || known.starts_with('/') || known.starts_with('\\');
            const bool isUp = known == ".." || known.contains("../") || known.contains("..\\") || known.ends_with("/..") || known.ends_with("\\..");
            if ((isAbsolute || isUp) && !IsNowhere({part, part, false}) && !All(known, CanRead)) return false;
            if (std::ranges::any_of(places, [&](const fs::path& from) { const Place place = PlaceOf(folder, from, known); std::error_code problem; return (!place.isInside && fs::exists(from / PathFrom(known), problem)) || (place.isInside && (place.isKey || (place.isProtected && !isReader))); })) return false; // also through a link that leads out
        }
        return true;
    }

    /// The words that are no options, and false when there is an option that is not in the list.
    static bool Plain(const std::vector<Word>& given, const Names& options, std::vector<Word>& plain) {
        for (const Word& word : given) {
            if (!word.text.starts_with('-') || word.text == "-") plain.push_back(word);
            else if (!Has(options, Lower(word.text))) return false;
        }
        return true;
    }

    bool Git(const std::vector<Word>& given) const {
        if (given.empty()) return true;
        const std::string what = given[0].text;
        const std::vector<Word> rest(given.begin() + 1, given.end());
        static const Names safe = {"status", "log", "diff", "show", "add", "commit", "branch", "blame", "grep", "rev-parse", "rev-list", "ls-files", "ls-tree", "describe", "shortlog", "merge-base", "name-rev", "cat-file", "tag", "remote", "switch", "checkout", "merge", "fetch", "pull", "stash", "worktree", "config", "submodule", "version", "check-ignore"};
        if (!Has(safe, what)) return false; // also "-c", which can name a program
        const auto first = [&] { return rest.empty() ? std::string() : rest[0].text; }();
        static const Names bad = {"--force", "--hard", "--output", "--exec", "--upload-pack", "--ext-diff", "--textconv", "--no-verify", "--amend", "--delete", "--move", "--copy", "--discard-changes", "--open-files-in-pager", "--force-create", "--orphan", "--edit-description", "--force-with-lease", "--prune", "--interactive", "--patch", "--edit", "--git-dir", "--work-tree", "--pathspec-from-file", "--template", "--gpg-sign", "--file"};
        const std::string_view letters = what == "commit" ? "nCcFte" : what == "branch" || what == "tag" ? "fdDmMcCFsu" : what == "switch" || what == "checkout" ? "fCB" : what == "add" ? "fiep" : what == "grep" ? "O" : what == "diff" || what == "show" || what == "log" ? "o" : what == "fetch" || what == "pull" ? "pfr" : "f";
        for (size_t at = 0; at < rest.size(); ++at) {
            const std::string& word = rest[at].text;
            if (what == "commit" && at > 0 && (rest[at - 1].text == "-m" || rest[at - 1].text == "-am" || rest[at - 1].text == "--message")) continue; // the words of the commit
            if (word.contains("::") || (word.starts_with('+') && (what == "fetch" || what == "pull"))) return false;
            if (word.starts_with("--")) {
                const std::string name = Lower(word.substr(0, word.find('=')));
                if (std::ranges::any_of(bad, [&](std::string_view each) { return name.size() > 3 && each.starts_with(name); })) return false; // git takes the beginning of a name too
            } else if (word.starts_with('-') && word.substr(0, word.find_first_of("0123456789=")).find_first_of(letters) != std::string::npos) return false;
        }
        if (what == "checkout") return first == "-b" && rest.size() == 2 && !rest[1].text.starts_with('-');
        if (what == "remote") return rest.empty() || first == "-v" || first == "get-url" || first == "show";
        if (what == "stash" || what == "worktree") return first == "list" || (what == "stash" && first == "show");
        if (what == "config") return first == "--get" || first == "--list" || first == "-l";
        if (what == "submodule") return rest.empty() || first == "status";
        return true;
    }

    /// Programs that run what a project says, fetch what it needs and give it to the world.
    static bool Runner(const std::string& name, const std::vector<Word>& given) {
        static const Names never = {"publish", "unpublish", "deploy", "release", "push", "login", "logout", "adduser", "token", "owner", "access", "dist-tag", "config", "link", "exec", "dlx", "x", "create", "upload", "yank", "global", "uninstall", "tool", "nuget", "workload", "profile", "root", "init", "new"};
        static const Names installs = {"install", "i", "add", "ci", "sync", "get", "fetch", "update", "upgrade", "up", "u", "require", "pip", "self"};
        if (given.empty()) return name == "make" || name == "nmake" || name == "ninja" || name == "just"; // "yarn" alone installs
        return std::ranges::none_of(given, [&](const Word& word) {
            const std::string text = Lower(word.text);
            if (text.starts_with("-")) return text == "-g" || text == "-e" || text == "-p" || text == "--install" || std::ranges::any_of(Names{"--global", "--location", "--prefix", "--root", "--target-dir", "--with", "--from", "--eval", "--exec", "--config", "--registry", "--script-shell"}, [&](std::string_view start) { return text.starts_with(start); });
            if (Has(installs, text) || text.starts_with("http") || (text.contains('@') && (name == "go" || name == "deno" || name == "bun")) || text.starts_with("npm:") || text.starts_with("jsr:")) return true;
            return std::ranges::any_of(never, [&](std::string_view each) { return text == each || text.starts_with(std::string(each) + ":") || text.ends_with(":" + std::string(each)); });
        });
    }

    /// Only asks for a page: nothing is sent and no file is written.
    bool Curl(const std::string& name, const std::vector<Word>& given) const {
        static const Names curl = {"--silent", "--show-error", "--location", "--fail", "--head", "--include", "--verbose", "--compressed"}, wget = {"-q", "-nv", "--quiet"};
        for (size_t at = 0; at < given.size(); ++at) {
            const std::string& text = given[at].text;
            const bool isFile = text == (name == "curl" ? "-o" : "-O") || text == (name == "curl" ? "--output" : "--output-document");
            if (isFile) {
                ++at;
                if (at >= given.size() || (!IsNowhere(given[at]) && given[at].text != "-")) return false;
            } else if (text == "--max-time" || text == "-m" || text == "--connect-timeout") ++at;
            else if (text.starts_with('-') && !Has(name == "curl" ? curl : wget, text) && !(name == "curl" && text.size() > 1 && text[1] != '-' && text.find_first_not_of("sSLfIiv", 1) == std::string::npos)) return false;
        }
        return name == "curl" || std::ranges::contains(given, "-", &Word::text); // wget writes a file when nothing else is said
    }

    /// Those that look into every file of a folder.
    bool Search(const std::string& name, const std::vector<Word>& given) const {
        const auto isShort = [](const std::string& text) { return text.size() > 1 && text[0] == '-' && text[1] != '-'; };
        if (name == "rg") {
            bool isGlob = false; // the word after "-g"
            for (const Word& word : given) {
                const std::string& text = word.text;
                if (isGlob) {
                    if (!IsGlobSafe(text)) return false;
                    isGlob = false;
                } else if (text == "-g" || text == "--glob" || text == "--iglob") {
                    isGlob = true;
                } else if (text.starts_with("--glob=") || text.starts_with("--iglob=")) {
                    if (!IsGlobSafe(text.substr(text.find('=') + 1))) return false;
                } else if (text.starts_with("--")) {
                    static const Names safe = {"--files", "--line-number", "--no-heading", "--heading", "--ignore-case", "--smart-case", "--case-sensitive", "--count", "--count-matches", "--files-with-matches", "--files-without-match", "--fixed-strings", "--word-regexp", "--multiline", "--max-count", "--max-depth", "--context", "--after-context",
                                               "--before-context", "--type", "--type-not", "--sort", "--color", "--column", "--only-matching", "--json", "--stats", "--no-messages", "--regexp", "--invert-match", "--pcre2", "--max-columns", "--with-filename", "--no-filename", "--no-line-number", "--trim", "--"};
                    if (!Has(safe, text.substr(0, text.find('=')))) return false;
                } else if (isShort(text) && text.find_first_not_of("nilcSsHhNFwvUoxPmABCtTeqjIMp0123456789", 1) != std::string::npos && !text.starts_with("-t") && !text.starts_with("-T")) return false;
            }
            return !isGlob;
        }
        const bool isDeep = std::ranges::any_of(given, [&](const Word& word) { return (isShort(word.text) && word.text.find_first_of("rRd") != std::string::npos) || word.text.starts_with("--rec") || word.text.starts_with("--der") || word.text.starts_with("--dir"); });
        if (!isDeep) return true;
        std::vector<std::string> plain;
        for (const Word& word : given)
            if (!word.text.starts_with('-')) plain.push_back(word.text);
        if (plain.size() < 2) return false; // the first one is what it looks for, and without another one it looks everywhere
        return std::ranges::all_of(plain.begin() + 1, plain.end(), [&](const std::string& path) {
            return All(path, [](const Place& place) { return CanRead(place) && !place.isRoot && !place.isProtected; }) && std::ranges::none_of(places, [&](const fs::path& from) { return MayHoldKeys(from / PathFrom(path)); });
        });
    }

    bool Shell(const std::string& name, const std::vector<Word>& given) {
        if (depth > 1 || given.empty()) return false;
        for (size_t at = 0; at < given.size(); ++at) {
            const std::string option = Lower(given[at].text);
            if (option == "-noprofile" || option == "-nologo" || option == "-noninteractive") continue;
            const bool isWhole = at + 2 == given.size() && given[at + 1].isQuoted;
            if ((option == "-c" || option == "-lc" || option == "-command") && name != "cmd" && isWhole) return ++depth, Line(given[at + 1].text);
            return !option.starts_with('-') && !option.starts_with('/') && name != "cmd" && Changes(given[at]); // a script of the project, as python runs one
        }
        return false;
    }

    bool Command(const Part& part) {
        for (const Word& word : part.writes)
            if (!IsNowhere(word) && !Changes(word)) return false;
        for (const Word& word : part.reads)
            if (!All(word.text, CanRead)) return false;
        if (part.words.empty()) return true;
        const Word& first = part.words[0];
        const bool isPath = first.text.find_first_of("/\\:") != std::string::npos;
        std::string name = Lower(first.text.substr(first.text.find_last_of("/\\") + 1)), bare = Lower(first.bare.substr(first.bare.find_last_of("/\\") + 1));
        for (std::string* each : {&name, &bare})
            for (const std::string_view end : {".exe", ".cmd", ".bat", ".com", ".ps1", ".sh"})
                if (each->ends_with(end)) each->resize(each->size() - end.size());
        if (name == "." || !HasOnly(name, "_.+-") || !HasOnly(bare, "_.+-")) return false; // also "NAME=value", which can change what any program does
        if (isPath && !All(first.text, CanRead)) return false;
        for (const std::string& each : {name, bare}) {
            const std::string plain = each.substr(0, each.find('.')); // mkfs.ext4
            if (Has(kAsks, each) || Has(kAsks, plain)) return false;
            if (const size_t line = each.find('-'); line != std::string::npos && Has(kVerbs, each.substr(0, line)) && !Has(kCmdlets, each)) return false;
        }
        if (first.text != first.bare) return false; // Bash reads "r\m" as "rm"
        const std::vector<Word> given(part.words.begin() + 1, part.words.end());
        const bool isGit = name == "git", isReader = Has(kReaders, name) || isGit;
        for (const Word& word : given) {
            if (!isPath && word.text != word.bare && (word.bare.starts_with('-') || word.text.starts_with('-'))) return false; // "\-rf"
            const bool isWords = isGit && given[0].text == "commit" && word.isQuoted && word.text.contains(' ');
            static const Names slashes = {"findstr", "dir", "tree", "type", "fc", "where"};
            const bool isOption = Has(slashes, name) && word.text.size() == 2 && word.text[0] == '/';
            if (!isWords && !isOption && !IsWordFine(word, isReader)) return false;
        }
        std::vector<Word> plain;
        if (name == "cd" || name == "pushd" || name == "chdir" || name == "sl" || name == "set-location") {
            if (given.size() != 1 || !All(given[0].text, [](const Place& place) { return CanRead(place) && !place.isProtected; })) return false;
            for (size_t at = 0, all = places.size(); at < all; ++at) places.push_back(places[at] / PathFrom(given[0].text));
            return places.size() < 64;
        }
        if (name == "popd" || name == "pop-location") return false;
        if (Has(kDeletes, name)) return Plain(given, {"-f", "-force", "-v", "-i", "-path", "-literalpath", "-verbose"}, plain) && !plain.empty() && std::ranges::all_of(plain, [&](const Word& word) { return Changes(word); });
        if (Has(kWrites, name)) {
            if (!Plain(given, {"-f", "-force", "-v", "-n", "-p", "-r", "-a", "-recurse", "-path", "-literalpath", "-destination", "-newname", "-itemtype", "-type", "-filepath", "-append", "-verbose"}, plain) || plain.empty()) return false;
            if (name == "new-item" || name == "ni") // a link would lead somewhere else
                for (size_t at = 0; at + 1 < given.size(); ++at)
                    if (const std::string option = Lower(given[at].text), kind = Lower(given[at + 1].text); (option == "-itemtype" || option == "-type") && kind != "file" && kind != "directory") return false;
            return std::ranges::all_of(plain, [&](const Word& word) { return Changes(word); });
        }
        if (Has(kWritesText, name)) {
            const auto option = std::ranges::find_if(given, [](const Word& word) { const std::string text = Lower(word.text); return text == "-path" || text == "-literalpath" || text == "-filepath"; });
            if (option != given.end()) return option + 1 != given.end() && Changes(option[1]);
            return !given.empty() && !given[0].text.starts_with('-') && Changes(given[0]);
        }
        if (isGit) return Git(given);
        if (Has(kShells, name)) return Shell(name, given);
        const auto hasOption = [&](std::initializer_list<std::string_view> starts) { return std::ranges::any_of(given, [&](const Word& word) { return std::ranges::any_of(starts, [&](std::string_view start) { return Lower(word.text).starts_with(start); }); }); };
        if (Has(kLanguages, name)) {
            if (given.empty() || given[0].text == "-") return false; // it reads its program from somewhere else
            if (name == "deno" || name == "bun") return !Has({"eval", "-e", "x", "-", "--eval", "-p", "--print", "repl", "upgrade", "install", "compile"}, Lower(given[0].text)) && Runner(name, given);
            size_t at = 0;
            for (; at < given.size() && given[at].text.starts_with('-'); ++at) {
                const std::string& text = given[at].text;
                if ((name.starts_with("py")) && text == "-m") {
                    if (at + 1 >= given.size()) return false;
                    const std::string module = Lower(given[at + 1].text);
                    return Has({"pytest", "unittest", "mypy", "ruff", "black", "isort", "flake8", "pylint", "coverage", "compileall", "py_compile", "json.tool", "doctest"}, module);
                }
                if (!Has({"-B", "-u", "-I", "-S", "-s", "-E", "-O", "-3", "--version", "-V", "-v", "--test", "--check"}, text) && text != "-X" && text != "-W") return false; // "-c" and "-e" bring the program itself
                if (text == "-X" || text == "-W") ++at;
            }
            return at < given.size() || Has({"--version", "-V", "-v"}, given.back().text);
        }
        if (name == "curl" || name == "wget") return Curl(name, given);
        if (name == "gh") return given.size() > 1 && Has({"pr", "issue", "run", "repo", "release", "workflow"}, given[0].text) && Has({"view", "list", "status", "diff", "checks"}, given[1].text);
        if (name == "sed") {
            const auto script = std::ranges::find_if(given, [](const Word& word) { return !word.text.starts_with('-'); });
            return script != given.end() && script->text.find_first_not_of("0123456789,;p") == std::string::npos && std::ranges::all_of(given, [](const Word& word) { return !word.text.starts_with('-') || word.text == "-n"; });
        }
        if (name == "find" || name == "fd") return !hasOption({"-delete", "-exec", "-ok", "-fprint", "-fls", "-x", "--exec"});
        if (name == "rg" || name == "grep") return Search(name, given);
        if (name == "findstr") return !hasOption({"/s"});
        if (name == "sort") return !hasOption({"-o", "--output", "--compress"});
        if (name == "cmake" && std::ranges::any_of(given, [](const Word& word) { return word.text == "-E" || word.text == "-P"; })) return false;
        if (Has(kRunners, name)) return Runner(name, given);
        return isPath || Has(kReaders, name) || Has(kCmdlets, name) || Has(kKnown, name); // a program of the project runs as its scripts do
    }

    bool Line(const std::string& line) {
        const std::optional<std::vector<Part>> parts = PartsOf(line);
        return parts && !parts->empty() && std::ranges::all_of(*parts, [&](const Part& part) { return Command(part); });
    }
};

// ─── The tools of the agents ────────────────────────────────────────────────

enum class Does { Unknown, Reads, Changes, Runs };

/// A server of the person can call its tool as it likes, so a name counts only when it is not one of a server.
Does WhatItDoes(const AskedUse& use) {
    const std::string name = Lower(use.tool), kind = Lower(use.kind);
    if (name.contains("__") || name.starts_with("mcp") || name == "use_tool" || use.input.contains("server_name") || use.input.contains("tool_input")) return Does::Unknown;
    static const Names reads = {"read", "read_file", "readfile", "glob", "grep", "list_dir", "ls", "list", "search", "grep_search", "file_search", "list_directory"};
    static const Names changes = {"edit", "edit_file", "write", "write_file", "writefile", "search_replace", "strreplace", "str_replace", "multiedit", "multi_edit", "create_file", "changes of files", "strreplacefile", "delete_file"};
    static const Names runs = {"bash", "shell", "powershell", "run_terminal_cmd", "run_terminal_command", "run_command", "execute", "terminal"};
    if (Has(reads, name)) return kind.empty() || kind == "read" || kind == "search" ? Does::Reads : Does::Unknown;
    if (Has(changes, name)) return kind.empty() || kind == "edit" || (kind == "delete" && name == "delete_file") ? Does::Changes : Does::Unknown;
    if (Has(runs, name)) return kind.empty() || kind == "execute" ? Does::Runs : Does::Unknown;
    if (kind == "read" || kind == "search") return Does::Reads; // the name is a sentence about the work
    if (kind == "edit") return Does::Changes;
    return kind == "execute" ? Does::Runs : Does::Unknown;
}

} // namespace

bool IsSafeUse(const fs::path& folder, const std::string& mode, const AskedUse& use) {
    if ((mode != "acceptEdits" && mode != "auto") || !use.input.is_object() || folder.empty()) return false;
    const Does does = WhatItDoes(use);
    const std::string command = TextOf(use.input, "command");
    if (does == Does::Unknown || (does == Does::Runs) != use.input.contains("command")) return false;
    std::vector<std::string> paths = use.paths;
    if (!TakePaths(use.input, paths)) return false;
    const auto are = [&](bool (*test)(const Place&)) { return std::ranges::all_of(paths, [&](const std::string& path) { return test(PlaceOf(folder, folder, path)); }); };
    if (does == Does::Changes) return !paths.empty() && are(CanChange);
    if (!are(CanRead)) return false;
    if (does == Does::Reads) {
        const bool findsNames = Lower(use.tool).contains("glob") || Lower(use.tool).contains("file_search");
        for (const char* field : {"glob", "include"})
            if (const std::string text = TextOf(use.input, field); !text.empty() && !IsGlobSafe(text)) return false;
        for (const char* field : {"glob_pattern", findsNames ? "pattern" : "glob_pattern"})
            if (const std::string text = TextOf(use.input, field); text.contains("..") || text.starts_with('/') || text.starts_with('\\') || text.starts_with('~') || text.contains(':') || text.contains(".env") || IsKeyFile(text)) return false;
        return !paths.empty() || !TextOf(use.input, "pattern").empty() || !TextOf(use.input, "glob_pattern").empty() || !TextOf(use.input, "query").empty();
    }
    if (mode != "auto" || command.empty() || command.size() > 4000) return false;
    fs::path from = folder;
    for (const char* field : {"cwd", "workdir", "working_directory", "workingDirectory", "directory"})
        if (const std::string text = TextOf(use.input, field); !text.empty()) from = folder / PathFrom(text);
    return Judge{folder, {from}}.Line(command);
}

} // namespace next
