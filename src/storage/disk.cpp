#include "storage/disk.h"
#include "platform/files.h"
#include "platform/process.h"
#include <algorithm>
#include <array>
#include <format>
#include <string_view>
#include <system_error>
#include <windows.h>

namespace next {
namespace {

namespace fs = std::filesystem;

std::wstring RootOf(const fs::path& folder) { return folder.root_path().make_preferred().wstring(); }

std::wstring ValueOf(const wchar_t* name) {
    std::wstring value(GetEnvironmentVariableW(name, nullptr, 0), L'\0');
    value.resize(GetEnvironmentVariableW(name, value.data(), static_cast<DWORD>(value.size())));
    return value;
}

/// The whole path in small letters and with \ at its end, to compare. Windows writes long names also as BOLADO~1.
std::wstring Comparable(const fs::path& path) {
    std::wstring text = path.lexically_normal().make_preferred().wstring();
    std::wstring whole(GetLongPathNameW(text.c_str(), nullptr, 0), L'\0');
    whole.resize(GetLongPathNameW(text.c_str(), whole.data(), static_cast<DWORD>(whole.size())));
    if (!whole.empty()) text = std::move(whole);
    CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
    if (!text.ends_with(L'\\')) text += L'\\';
    return text;
}

} // namespace

std::string DiskName(const fs::path& folder) { return PathText(folder.root_path()); }

std::string WhyNoDisk(const fs::path& folder) {
    const UINT kind = GetDriveTypeW(RootOf(folder).c_str());
    if (kind == DRIVE_REMOTE) return std::format("The disk {} is one of the network, and a link cannot lead there", DiskName(folder));
    return kind == DRIVE_FIXED || kind == DRIVE_REMOVABLE || kind == DRIVE_RAMDISK ? "" : std::format("The disk {} is not there", DiskName(folder));
}

std::optional<uint64_t> FreeOnDisk(const fs::path& folder) {
    ULARGE_INTEGER free{};
    if (!GetDiskFreeSpaceExW(RootOf(folder).c_str(), &free, nullptr, nullptr)) return std::nullopt;
    return free.QuadPart;
}

bool KeepsDates(const fs::path& folder) {
    wchar_t name[MAX_PATH + 1] = L"";
    GetVolumeInformationW(RootOf(folder).c_str(), nullptr, 0, nullptr, nullptr, nullptr, name, MAX_PATH);
    return _wcsicmp(name, L"NTFS") == 0 || _wcsicmp(name, L"ReFS") == 0;
}

bool IsTemporaryOfSystem(const fs::path& folder) {
    return std::ranges::any_of(std::to_array({L"LOCALAPPDATA", L"SystemRoot"}), [text = Comparable(folder)](const wchar_t* name) {
        const std::wstring above = ValueOf(name);
        return !above.empty() && text.starts_with(Comparable(fs::path(above) / "Temp"));
    });
}

std::string PrepareFolder(const fs::path& folder) {
    if (!folder.is_absolute()) return PathText(folder) + " is not a whole path, such as L:/NextCache";
    std::error_code problem;
    fs::create_directories(folder, problem);
    if (problem) return PathText(folder) + " could not be made: " + problem.message();
    const std::wstring file = folder / (L".next-" + std::to_wstring(OwnId()));
    const HANDLE written = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (written == INVALID_HANDLE_VALUE) return PathText(folder) + " cannot be written: " + std::system_category().message(static_cast<int>(GetLastError()));
    CloseHandle(written);
    return "";
}

void AskNobodyForDisks() { SetThreadErrorMode(SEM_FAILCRITICALERRORS, nullptr); }

struct StorageTurn::State {
    HANDLE mutex;
};

StorageTurn::StorageTurn(const std::string& name) : m_state(std::make_unique<State>(CreateMutexW(nullptr, FALSE, (LR"(Local\NextEditor-storage-)" + PathFrom(name).wstring()).c_str()))) {
    const DWORD state = m_state->mutex ? WaitForSingleObject(m_state->mutex, 0) : WAIT_FAILED;
    m_isMine = state == WAIT_OBJECT_0 || state == WAIT_ABANDONED;
}

StorageTurn::~StorageTurn() {
    if (m_isMine) ReleaseMutex(m_state->mutex);
    if (m_state->mutex) CloseHandle(m_state->mutex);
}

} // namespace next
