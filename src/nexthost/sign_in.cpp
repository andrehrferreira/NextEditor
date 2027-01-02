#include "nexthost/sign_in.h"
#include "platform/process.h"
#include <system_error>
#ifdef _WIN32
#include <windows.h>
#else
#include "platform/files.h"
#include <cstdlib>
#endif

namespace next {
namespace {

[[maybe_unused]] constexpr const wchar_t* kName = L"NextEditor";

#ifdef _WIN32
std::wstring ValueOf(const std::wstring& place) {
    std::wstring value(32767, L'\0');
    DWORD size = static_cast<DWORD>(value.size() * sizeof(wchar_t));
    if (RegGetValueW(HKEY_CURRENT_USER, place.c_str(), kName, RRF_RT_REG_SZ, nullptr, value.data(), &size) != ERROR_SUCCESS) return {};
    return value.c_str(); // up to its zero
}
#endif

} // namespace

std::string StartWithWindows(bool starts, const std::filesystem::path& program, const std::vector<std::string>& arguments, const std::wstring& place) {
#ifdef _WIN32
    const std::wstring wanted = starts ? CommandLineOf(program, arguments) : L"";
    if (ValueOf(place) == wanted) return "";
    const LSTATUS status = starts ? RegSetKeyValueW(HKEY_CURRENT_USER, place.c_str(), kName, REG_SZ, wanted.c_str(), static_cast<DWORD>((wanted.size() + 1) * sizeof(wchar_t)))
                                  : RegDeleteKeyValueW(HKEY_CURRENT_USER, place.c_str(), kName);
    return status == ERROR_SUCCESS ? "" : std::system_category().message(status);
#else
    (void)place;
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    const char* home = std::getenv("HOME");
    std::filesystem::path autostart;
    if (xdg && *xdg) autostart = std::filesystem::path(xdg) / "autostart/nexteditor.desktop";
    else if (home && *home) autostart = std::filesystem::path(home) / ".config/autostart/nexteditor.desktop";
    else return "HOME is not set";
    if (!starts) {
        std::error_code ec;
        std::filesystem::remove(autostart, ec);
        return ec ? ec.message() : std::string{};
    }
    std::string exec = PathText(program);
    for (const auto& a : arguments) exec += " " + a;
    const std::string desktop = "[Desktop Entry]\nType=Application\nName=NextEditor\nExec=" + exec + "\nX-GNOME-Autostart-enabled=true\n";
    return WriteWhole(autostart, desktop);
#endif
}

} // namespace next
