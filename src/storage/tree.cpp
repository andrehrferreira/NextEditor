#include "storage/tree.h"
#include "platform/files.h"
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <memory>
#include <string_view>
#include <system_error>
#include <vector>
#include <windows.h>
#include <winioctl.h>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr uint64_t kStart = 14695981039346656037ull; // FNV-1a

struct Close {
    using pointer = HANDLE;
    void operator()(HANDLE handle) const { CloseHandle(handle); }
};
using Handle = std::unique_ptr<void, Close>;

struct CloseSearch {
    void operator()(void* search) const { FindClose(search); }
};

/// What a junction is on the disk. The headers of Windows for programs do not have it.
struct Junction {
    DWORD tag;
    WORD size, unused;
    WORD targetStart, targetSize, shownStart, shownSize;
    wchar_t names[1];
};
constexpr size_t kBeforeNames = offsetof(Junction, names), kBeforeStarts = offsetof(Junction, targetStart);
constexpr std::wstring_view kWhole = LR"(\\?\)", kWholeShare = LR"(\\?\UNC\)", kOfTheSystem = LR"(\??\)";

std::string Problem(const fs::path& path, DWORD code = GetLastError()) { return PathText(path) + ": " + std::system_category().message(static_cast<int>(code)); }

/// The path without a limit of its length, and with each name as it is: without this, Windows changes one that ends with a dot.
std::wstring Wide(const fs::path& path) {
    std::wstring text = path.lexically_normal().make_preferred().wstring();
    if (text.starts_with(kWhole)) return text;
    if (text.starts_with(LR"(\\)")) return std::wstring(kWholeShare) + text.substr(2);
    return std::wstring(kWhole) + text;
}

fs::path Short(const std::wstring& text) {
    if (text.starts_with(kWholeShare)) return LR"(\\)" + text.substr(kWholeShare.size());
    return text.starts_with(kWhole) ? text.substr(kWhole.size()) : text;
}

Handle Open(const fs::path& path, DWORD rights, DWORD others, DWORD more = 0) {
    const HANDLE opened = CreateFileW(Wide(path).c_str(), rights, others, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | more, nullptr);
    return Handle(opened == INVALID_HANDLE_VALUE ? nullptr : opened);
}

/// A folder that is only in the cloud has a mark like the one of a link, and is none.
bool IsLink(DWORD attributes, DWORD tag) { return (attributes & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(tag); }
bool IsLink(const WIN32_FIND_DATAW& item) { return IsLink(item.dwFileAttributes, item.dwReserved0); }
uint64_t SizeOf(const WIN32_FIND_DATAW& item) { return static_cast<uint64_t>(item.nFileSizeHigh) << 32 | item.nFileSizeLow; }

uint64_t Mixed(uint64_t number, const void* bytes, size_t size) {
    for (size_t i = 0; i < size; ++i) number = (number ^ static_cast<const unsigned char*>(bytes)[i]) * 1099511628211ull;
    return number;
}

/// Calls `visit` for all that is in this folder, until it returns a problem.
std::string Each(const fs::path& folder, auto visit) {
    WIN32_FIND_DATAW item;
    const HANDLE first = FindFirstFileExW((Wide(folder) + L"\\*").c_str(), FindExInfoBasic, &item, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (first == INVALID_HANDLE_VALUE) return Problem(folder);
    const std::unique_ptr<void, CloseSearch> search(first);
    do {
        const std::wstring_view name = item.cFileName;
        if (name == L"." || name == L"..") continue;
        if (std::string problem = visit(item); !problem.empty()) return problem;
    } while (FindNextFileW(first, &item));
    const DWORD end = GetLastError();
    return end == ERROR_NO_MORE_FILES ? "" : Problem(folder, end);
}

bool IsGit(const wchar_t* name) { return CompareStringOrdinal(name, -1, L".git", -1, TRUE) == CSTR_EQUAL; }

void Look(const fs::path& folder, uint64_t above, const std::atomic<bool>& isStopped, TreeSize& size) {
    int parts = 0; // of a repository without files to work on, which has no .git
    std::vector<std::pair<fs::path, uint64_t>> inside;
    const std::string problem = Each(folder, [&](const WIN32_FIND_DATAW& item) -> std::string {
        if (isStopped) return "it was canceled";
        const std::wstring_view name = item.cFileName;
        const uint64_t bytes = SizeOf(item), number = Mixed(above, name.data(), (name.size() + 1) * sizeof(wchar_t));
        if (IsGit(item.cFileName)) size.hasRepository = true;
        if (IsLink(item)) {
            ++size.links;
            return "";
        }
        if (item.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            ++size.folders;
            size.names += number;
            parts += name == L"objects" || name == L"refs";
            inside.emplace_back(folder / name, number);
            return "";
        }
        parts += name == L"HEAD";
        const uint64_t written = static_cast<uint64_t>(item.ftLastWriteTime.dwHighDateTime) << 32 | item.ftLastWriteTime.dwLowDateTime;
        ++size.files;
        size.bytes += bytes;
        size.newest = std::max(size.newest, static_cast<int64_t>(written / 10000000) - 11644473600);
        size.names += Mixed(number, &bytes, sizeof(bytes));
        size.dates += Mixed(number, &written, sizeof(written));
        return "";
    });
    if (parts == 3) size.hasRepository = true;
    if (size.problem.empty()) size.problem = problem;
    for (const auto& [each, number] : inside) {
        if (isStopped) return;
        Look(each, number, isStopped, size);
    }
}

std::string Delete(const fs::path& folder, bool isFirst, const std::atomic<bool>& isStopped, std::atomic<uint64_t>& bytes) {
    // While it is open like this, nobody can delete it or give it or a folder above it another name, so no link can come in its place.
    const Handle held = Open(folder, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_FLAG_OPEN_REPARSE_POINT);
    FILE_ATTRIBUTE_TAG_INFO kind{};
    if (!held || !GetFileInformationByHandleEx(held.get(), FileAttributeTagInfo, &kind, sizeof(kind))) return Problem(folder);
    if (IsLink(kind.FileAttributes, kind.ReparseTag) || !(kind.FileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return PathText(folder) + " is a link now";
    if (isFirst && !IsSamePath(RealPath(folder), folder)) return PathText(folder) + " leads to another place now";
    struct Item {
        fs::path path;
        uint64_t bytes;
        bool isFolder;
    };
    std::vector<Item> items; // first all names, because some disks leave some out when they are deleted meanwhile
    std::string problem = Each(folder, [&](const WIN32_FIND_DATAW& item) -> std::string {
        if (IsGit(item.cFileName)) return PathText(folder) + " is a repository of git";
        const bool isFolder = (item.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !IsLink(item);
        items.push_back({folder / item.cFileName, isFolder ? 0 : SizeOf(item), isFolder});
        return "";
    });
    for (const Item& item : items) {
        if (isStopped && problem.empty()) problem = "it was canceled";
        if (problem.empty() && item.isFolder) problem = Delete(item.path, false, isStopped, bytes);
        if (problem.empty()) problem = DeleteOne(item.path);
        if (!problem.empty()) break;
        bytes += item.bytes;
    }
    return problem;
}

} // namespace

TreeSize LookInside(const fs::path& folder, const std::atomic<bool>& isStopped) {
    TreeSize size;
    Look(folder, kStart, isStopped, size);
    return size;
}

std::vector<FolderIn> FoldersIn(const fs::path& folder) {
    std::vector<FolderIn> found;
    Each(folder, [&](const WIN32_FIND_DATAW& item) -> std::string {
        if (item.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) found.push_back({item.cFileName, IsLink(item)});
        return "";
    });
    return found;
}

std::string DeleteInside(const fs::path& folder, const std::atomic<bool>& isStopped, std::atomic<uint64_t>& bytes) {
    return Delete(folder, true, isStopped, bytes);
}

std::string DeleteOne(const fs::path& path) {
    const Handle opened = Open(path, DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_FLAG_OPEN_REPARSE_POINT);
    if (!opened) return Problem(path);
    // The mark "read only" is one for all names of a file, so it is not taken away: another name can be in another project.
    FILE_DISPOSITION_INFO_EX now{FILE_DISPOSITION_FLAG_DELETE | FILE_DISPOSITION_FLAG_POSIX_SEMANTICS | FILE_DISPOSITION_FLAG_IGNORE_READONLY_ATTRIBUTE};
    if (SetFileInformationByHandle(opened.get(), FileDispositionInfoEx, &now, sizeof(now))) return "";
    const DWORD code = GetLastError();
    if (code != ERROR_INVALID_PARAMETER && code != ERROR_NOT_SUPPORTED && code != ERROR_INVALID_FUNCTION) return Problem(path, code);
    FILE_DISPOSITION_INFO old{TRUE}; // a disk that is not NTFS
    return SetFileInformationByHandle(opened.get(), FileDispositionInfo, &old, sizeof(old)) ? "" : Problem(path);
}

bool IsThere(const fs::path& path) { return GetFileAttributesW(Wide(path).c_str()) != INVALID_FILE_ATTRIBUTES; }

bool IsLink(const fs::path& path) {
    const Handle opened = Open(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_FLAG_OPEN_REPARSE_POINT);
    FILE_ATTRIBUTE_TAG_INFO kind{};
    return opened && GetFileInformationByHandleEx(opened.get(), FileAttributeTagInfo, &kind, sizeof(kind)) && IsLink(kind.FileAttributes, kind.ReparseTag);
}

std::string MakeJunction(const fs::path& link, const fs::path& target) {
    const std::wstring shown = fs::path(target).lexically_normal().make_preferred().wstring(), whole = std::wstring(kOfTheSystem) + shown;
    const size_t names = (whole.size() + shown.size() + 2) * sizeof(wchar_t);
    if (kBeforeNames + names > MAXIMUM_REPARSE_DATA_BUFFER_SIZE) return PathText(target) + " is too long for a link";
    std::vector<std::byte> bytes(kBeforeNames + names);
    Junction head{IO_REPARSE_TAG_MOUNT_POINT, static_cast<WORD>(bytes.size() - kBeforeStarts), 0, 0, static_cast<WORD>(whole.size() * sizeof(wchar_t)),
                  static_cast<WORD>((whole.size() + 1) * sizeof(wchar_t)), static_cast<WORD>(shown.size() * sizeof(wchar_t)), {}};
    std::memcpy(bytes.data(), &head, kBeforeNames);
    std::memcpy(bytes.data() + kBeforeNames, whole.c_str(), (whole.size() + 1) * sizeof(wchar_t));
    std::memcpy(bytes.data() + kBeforeNames + head.shownStart, shown.c_str(), (shown.size() + 1) * sizeof(wchar_t));
    if (!CreateDirectoryW(Wide(link).c_str(), nullptr)) return Problem(link);
    std::string problem;
    {
        const Handle made = Open(link, GENERIC_WRITE, 0, FILE_FLAG_OPEN_REPARSE_POINT);
        DWORD unused = 0;
        if (!made || !DeviceIoControl(made.get(), FSCTL_SET_REPARSE_POINT, bytes.data(), static_cast<DWORD>(bytes.size()), nullptr, 0, &unused, nullptr)) problem = Problem(link);
    }
    if (!problem.empty()) RemoveDirectoryW(Wide(link).c_str());
    return problem;
}

fs::path TargetOf(const fs::path& junction) {
    const Handle opened = Open(junction, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, FILE_FLAG_OPEN_REPARSE_POINT);
    std::vector<std::byte> bytes(MAXIMUM_REPARSE_DATA_BUFFER_SIZE);
    DWORD size = 0;
    if (!opened || !DeviceIoControl(opened.get(), FSCTL_GET_REPARSE_POINT, nullptr, 0, bytes.data(), static_cast<DWORD>(bytes.size()), &size, nullptr) || size < kBeforeNames) return {};
    Junction head;
    std::memcpy(&head, bytes.data(), kBeforeNames);
    if (head.tag != IO_REPARSE_TAG_MOUNT_POINT || kBeforeNames + head.targetStart + head.targetSize > size) return {};
    std::wstring target(head.targetSize / sizeof(wchar_t), L'\0');
    std::memcpy(target.data(), bytes.data() + kBeforeNames + head.targetStart, target.size() * sizeof(wchar_t));
    return target.starts_with(kOfTheSystem) ? target.substr(kOfTheSystem.size()) : target;
}

fs::path RealPath(const fs::path& path) {
    const Handle opened = Open(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE);
    if (!opened) return {};
    std::wstring text(GetFinalPathNameByHandleW(opened.get(), nullptr, 0, FILE_NAME_NORMALIZED), L'\0');
    text.resize(GetFinalPathNameByHandleW(opened.get(), text.data(), static_cast<DWORD>(text.size()), FILE_NAME_NORMALIZED));
    return Short(text);
}

bool IsSamePath(const fs::path& one, const fs::path& other) {
    std::wstring first = Wide(one), second = Wide(other);
    for (std::wstring* each : {&first, &second})
        if (each->ends_with(L'\\')) each->pop_back();
    return !one.empty() && !other.empty() && CompareStringOrdinal(first.c_str(), -1, second.c_str(), -1, TRUE) == CSTR_EQUAL;
}

bool IsInUse(const fs::path& folder) {
    const std::wstring name = Wide(folder);
    return !MoveFileExW(name.c_str(), name.c_str(), 0) && (GetLastError() == ERROR_ACCESS_DENIED || GetLastError() == ERROR_SHARING_VIOLATION);
}

} // namespace next
