#include "platform/files.h"
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <fcntl.h>
#include <format>
#include <fstream>
#include <iterator>
#include <langinfo.h>
#include <locale.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <system_error>
#include <thread>
#include <unistd.h>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr unsigned long kBetweenTries = 10; // milliseconds
/// Links that lead to links, as far as Linux follows them.
constexpr int kMostLinks = 40;

struct Lock {
    int descriptor;
    fs::path file;
};

/// The file at the end of the links, which is written. The link stays.
fs::path TargetOf(fs::path file) {
    std::error_code problem;
    for (int i = 0; i < kMostLinks && fs::is_symlink(file, problem); ++i) {
        const fs::path next = fs::read_symlink(file, problem);
        if (problem) break;
        file = next.is_absolute() ? next : file.parent_path() / next;
    }
    return file;
}

bool WriteAll(int descriptor, const std::string& text) {
    for (size_t from = 0; from < text.size();) {
        const ssize_t written = write(descriptor, text.data() + from, text.size() - from);
        if (written < 0 && errno != EINTR) return false;
        if (written > 0) from += static_cast<size_t>(written);
    }
    return true;
}

std::string Why() { return std::generic_category().message(errno); }

constexpr char32_t kBroken = 0xFFFFFFFF;

/// The letter that begins here, after which `at` is at the next one. kBroken for a byte that is not of whole UTF-8.
/// @ref Unicode "Table 3-7. Well-Formed UTF-8 Byte Sequences"
char32_t LetterAt(std::string_view text, size_t& at) {
    constexpr char32_t kSmallest[] = {0, 0, 0x80, 0x800, 0x10000}; // a shorter way to write a letter is not allowed
    const auto first = static_cast<unsigned char>(text[at]);
    const size_t length = first < 0x80 ? 1 : first >> 5 == 6 ? 2 : first >> 4 == 14 ? 3 : first >> 3 == 30 ? 4 : 0;
    char32_t letter = length == 1 ? first : first & (0x7Fu >> length);
    bool isWhole = length && at + length <= text.size();
    for (size_t i = 1; isWhole && i < length; ++i) {
        const auto next = static_cast<unsigned char>(text[at + i]);
        isWhole = next >> 6 == 2;
        letter = letter << 6 | (next & 63u);
    }
    isWhole = isWhole && letter >= kSmallest[length] && letter <= 0x10FFFF && (letter < 0xD800 || letter > 0xDFFF);
    at += isWhole ? length : 1;
    return isWhole ? letter : kBroken;
}

/// The order of the texts that the system has for this person. Null when it has none, as in a container, where the texts have
/// only the order of the numbers of their letters.
locale_t OrderOfPerson() {
    const locale_t order = newlocale(LC_ALL_MASK, "", nullptr);
    if (!order) return nullptr;
    if (std::string_view(nl_langinfo_l(CODESET, order)) == "UTF-8" && strcoll_l("a", "B", order) < 0) return order;
    freelocale(order);
    return nullptr;
}

/// The letters of U+00C0 to U+017F without what is over or under them, large ones as large ones. × ÷ Þ þ are as they are.
constexpr std::u32string_view kPlain = U"AAAAAAACEEEEIIIIDNOOOOO\u00D7OUUUUY\u00DEsaaaaaaaceeeeiiiidnooooo\u00F7ouuuuy\u00FEy"
                                       U"AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";
static_assert(kPlain.size() == 0x180 - 0xC0);

/// For a system without an order of its own: the letters of the languages of Europe that use the Latin ones come as the person
/// expects, a, á, B, and all the others by their numbers.
std::string KeyWithoutOrder(std::string_view text) {
    std::string letters, accents, sizes;
    for (size_t at = 0; at < text.size();) {
        const size_t from = at;
        const char32_t letter = LetterAt(text, at);
        const char32_t plain = letter >= 0xC0 && letter < 0x180 ? kPlain[letter - 0xC0] : letter;
        const bool isLarge = plain >= U'A' && plain <= U'Z';
        if (plain < 0x80) letters += static_cast<char>(isLarge ? plain + (U'a' - U'A') : plain);
        else letters += text.substr(from, at - from);
        accents += plain == letter ? '\2' : '\3';
        sizes += isLarge ? '\3' : '\2';
    }
    return letters + '\1' + accents + '\1' + sizes;
}

} // namespace

std::string ReadFile(const fs::path& file) {
    std::ifstream stream(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), {}};
}

bool IsText(std::string_view bytes) {
    constexpr size_t kLooked = 8000;
    return !bytes.substr(0, kLooked).contains('\0');
}

bool IsUtf8(std::string_view bytes) {
    for (size_t at = 0; at < bytes.size();)
        if (LetterAt(bytes, at) == kBroken) return false;
    return true;
}

std::string Decoded(std::string_view text) {
    std::string plain;
    for (size_t i = 0; i < text.size(); ++i) {
        unsigned int letter = 0;
        const char* const digits = text.data() + i + 1;
        if (text[i] == '%' && i + 2 < text.size() && std::from_chars(digits, digits + 2, letter, 16).ptr == digits + 2) plain += static_cast<char>(letter), i += 2;
        else plain += text[i];
    }
    return plain;
}

std::string SortKey(std::string_view text) {
    static const locale_t order = OrderOfPerson();
    if (!order) return KeyWithoutOrder(text);
    const std::string whole(text);
    std::string key(strxfrm_l(nullptr, whole.c_str(), 0, order), '\0');
    strxfrm_l(key.data(), whole.c_str(), key.size() + 1, order);
    return key;
}

std::string WriteWhole(const fs::path& file, const std::string& text) {
    std::error_code problem;
    fs::create_directories(file.parent_path(), problem);
    const fs::path target = TargetOf(file);
    struct stat old{};
    const bool isThere = stat(target.c_str(), &old) == 0;
    // A rename would replace also a file that the person protected from writing.
    if (isThere && access(target.c_str(), W_OK) != 0) return Why();
    fs::path unfinished = target;
    unfinished += "." + std::to_string(getpid()) + ".new"; // another editor may be writing the same file
    unlink(unfinished.c_str()); // one that is left of an editor that broke, or that another person put there
    // Until it has the rights of the old one, only the person can open it.
    const int descriptor = open(unfinished.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, isThere ? 0600 : 0666);
    if (descriptor < 0) return "the file cannot be written";
    // The new file is the old one for who reads it: the same rights, and the same owner when Linux allows it.
    if (isThere) {
        [[maybe_unused]] const int owned = fchown(descriptor, old.st_uid, old.st_gid);
        fchmod(descriptor, old.st_mode & 07777);
    }
    const bool isWritten = WriteAll(descriptor, text) && fsync(descriptor) == 0;
    const bool isClosed = close(descriptor) == 0;
    std::string wrong;
    if (!isWritten || !isClosed) wrong = "the file cannot be written";
    else if (rename(unfinished.c_str(), target.c_str()) != 0) wrong = Why();
    if (!wrong.empty()) {
        unlink(unfinished.c_str());
        return wrong;
    }
    // The name is safe on the disk only when its folder is.
    const fs::path folder = target.has_parent_path() ? target.parent_path() : fs::path(".");
    if (const int opened = open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC); opened >= 0) fsync(opened), close(opened);
    return "";
}

bool CanWriteIn(const fs::path& folder) {
    const fs::path file = folder / (".nexteditor-" + std::to_string(getpid()) + ".tmp");
    const int descriptor = open(file.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (descriptor < 0) return false;
    close(descriptor);
    unlink(file.c_str());
    return true;
}

FileTurn::FileTurn(const fs::path& file, unsigned long wait) {
    std::error_code problem;
    fs::create_directories(file.parent_path(), problem);
    fs::path lock = file;
    lock += ".lock";
    for (unsigned long waited = 0; !m_lock && waited <= wait; waited += kBetweenTries) {
        if (waited) std::this_thread::sleep_for(std::chrono::milliseconds(kBetweenTries));
        const int descriptor = open(lock.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (descriptor < 0) continue;
        // Whoever had the turn may have deleted the file between the two calls, and a lock on a file without a name stops nobody.
        struct stat held{}, named{};
        if (flock(descriptor, LOCK_EX | LOCK_NB) == 0 && fstat(descriptor, &held) == 0 && stat(lock.c_str(), &named) == 0 && held.st_ino == named.st_ino && held.st_dev == named.st_dev)
            m_lock = new Lock{descriptor, lock};
        else close(descriptor);
    }
}

FileTurn::~FileTurn() {
    if (auto* const lock = static_cast<Lock*>(m_lock)) {
        unlink(lock->file.c_str()); // while it is still ours
        close(lock->descriptor);
        delete lock;
    }
}

std::string PathText(const fs::path& path) {
    const std::u8string text = path.generic_u8string();
    return {text.begin(), text.end()};
}

fs::path PathFrom(const std::string& text) { return std::u8string(text.begin(), text.end()); }

std::u16string PathUnits(const fs::path& path) {
    constexpr char32_t kNoText = 0xFFFD, kFirstOfTwo = 0x10000;
    constexpr char16_t kHigh = 0xD800, kLow = 0xDC00;
    const std::string& bytes = path.native();
    std::u16string units;
    for (size_t at = 0; at < bytes.size();) {
        const char32_t read = LetterAt(bytes, at), letter = read == kBroken ? kNoText : read;
        if (letter < kFirstOfTwo) units += static_cast<char16_t>(letter);
        else units.append({static_cast<char16_t>(kHigh + ((letter - kFirstOfTwo) >> 10)), static_cast<char16_t>(kLow + ((letter - kFirstOfTwo) & 0x3FF))});
    }
    return units;
}

fs::path LongPath(const fs::path& path) { return path; }

std::string NameOfFolder(const fs::path& folder) {
    uint64_t number = 14695981039346656037ull; // FNV-1a, the same on every run
    for (const char letter : PathText(folder.lexically_normal())) number = (number ^ static_cast<unsigned char>(letter)) * 1099511628211ull;
    return std::format("{}-{:016x}", folder.has_filename() ? PathText(folder.filename()) : "root", number);
}

} // namespace next
