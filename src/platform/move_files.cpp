#include "platform/move_files.h"
#include <format>
#include <memory>
#include <system_error>
#include <windows.h>

namespace next {
namespace {

namespace fs = std::filesystem;

std::string Problem(DWORD code) { return std::system_category().message(static_cast<int>(code)); }

struct CloseSearch {
    void operator()(void* search) const { FindClose(search); }
};

/// The path in the way of Windows, also when it is longer than 260 letters.
std::wstring Wide(const fs::path& path) {
    std::wstring text = fs::path(path).make_preferred().wstring();
    if (text.size() >= MAX_PATH - 12 && path.is_absolute() && !text.starts_with(L"\\\\")) text.insert(0, L"\\\\?\\");
    return text;
}

std::string CopyInside(const fs::path& from, const fs::path& to, CopyWork& work);

std::string CopyFolder(const fs::path& from, const fs::path& to, CopyWork& work) {
    if (!CreateDirectoryW(Wide(to).c_str(), nullptr)) return Problem(GetLastError());
    WIN32_FIND_DATAW item;
    const HANDLE first = FindFirstFileExW(Wide(from / L"*").c_str(), FindExInfoBasic, &item, FindExSearchNameMatch, nullptr, 0);
    if (first == INVALID_HANDLE_VALUE) return Problem(GetLastError());
    const std::unique_ptr<void, CloseSearch> search(first);
    do {
        const std::wstring_view name = item.cFileName;
        if (name == L"." || name == L"..") continue;
        // A folder that is only in the cloud has such a mark too, and is no link.
        if ((item.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && (item.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && IsReparseTagNameSurrogate(item.dwReserved0)) {
            ++work.links;
            continue;
        }
        if (std::string problem = CopyInside(from / name, to / name, work); !problem.empty()) return problem;
    } while (FindNextFileW(first, &item));
    const DWORD end = GetLastError();
    return end == ERROR_NO_MORE_FILES ? "" : Problem(end);
}

std::string CopyInside(const fs::path& from, const fs::path& to, CopyWork& work) {
    if (work.isStopped) return "it was canceled";
    WIN32_FILE_ATTRIBUTE_DATA kind;
    if (!GetFileAttributesExW(Wide(from).c_str(), GetFileExInfoStandard, &kind)) return Problem(GetLastError());
    if (kind.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return CopyFolder(from, to, work);
    const auto isStopped = [](LARGE_INTEGER, LARGE_INTEGER, LARGE_INTEGER, LARGE_INTEGER, DWORD, DWORD, HANDLE, HANDLE, void* data) -> DWORD {
        return static_cast<CopyWork*>(data)->isStopped ? PROGRESS_CANCEL : PROGRESS_CONTINUE;
    };
    if (!CopyFileExW(Wide(from).c_str(), Wide(to).c_str(), isStopped, &work, nullptr, COPY_FILE_FAIL_IF_EXISTS)) {
        const DWORD code = GetLastError();
        return code == ERROR_REQUEST_ABORTED ? "it was canceled" : Problem(code);
    }
    ++work.files;
    work.bytes += static_cast<uint64_t>(kind.nFileSizeHigh) << 32 | kind.nFileSizeLow;
    return "";
}

} // namespace

std::string MoveOnDisk(const fs::path& from, const fs::path& to, bool* isOtherDisk) {
    if (MoveFileExW(Wide(from).c_str(), Wide(to).c_str(), 0)) return "";
    const DWORD code = GetLastError();
    if (isOtherDisk) *isOtherDisk = code == ERROR_NOT_SAME_DEVICE;
    return Problem(code);
}

std::string CopyOnDisk(const fs::path& from, const fs::path& to, CopyWork& work) {
    std::error_code unknown;
    if (fs::exists(to, unknown)) return Problem(ERROR_ALREADY_EXISTS);
    std::string problem = CopyInside(from, to, work);
    if (!problem.empty()) fs::remove_all(to, unknown);
    return problem;
}

fs::path FreeName(const fs::path& file) {
    std::error_code unknown;
    const bool isFolder = fs::is_directory(file, unknown);
    const std::wstring name = isFolder ? file.filename().wstring() : file.stem().wstring(), end = isFolder ? L"" : file.extension().wstring();
    for (int number = 1;; ++number) {
        std::wstring next = name + L" copy";
        if (number > 1) next += L" " + std::to_wstring(number);
        next += end;
        const fs::path free = file.parent_path() / next;
        if (!fs::exists(free, unknown)) return free;
    }
}

bool IsWithin(const fs::path& path, const fs::path& folder) {
    std::error_code unknown;
    for (fs::path at = path;; at = at.parent_path()) {
        if (fs::equivalent(at, folder, unknown)) return true;
        if (at == at.parent_path()) return false;
    }
}

} // namespace next
