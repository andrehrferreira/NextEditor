#include "platform/windows_log.h"
#include "platform/programs.h"
#include <algorithm>
#include <cstdio>
#include <format>
#include <map>
#include <memory>
#include <ranges>
#include <windows.h>

#include <winevt.h>

namespace next {
namespace {

constexpr DWORD kAtOnce = 32, kLongestText = 4096;
constexpr std::size_t kMost = 300;
/// The shutdown and what comes before it: the power, the devices of the disk and the screen, and errors of the hardware.
constexpr const wchar_t* kSystem = L"(Provider[@Name='Microsoft-Windows-Kernel-Power'] and (EventID=41 or EventID=42 or EventID=107 or EventID=109)) or (Provider[@Name='EventLog'] and (EventID=6006 or EventID=6008)) or "
                                   L"(Provider[@Name='User32'] and EventID=1074) or (Provider[@Name='Microsoft-Windows-Winlogon'] and EventID=7002) or Provider[@Name='Microsoft-Windows-WER-SystemErrorReporting'] or "
                                   L"((Level=1 or Level=2 or Level=3) and Provider[@Name='nvlddmkm' or @Name='amdkmdag' or @Name='igfx' or @Name='Display' or @Name='disk' or @Name='Ntfs' or @Name='Microsoft-Windows-Ntfs' or @Name='storahci' "
                                   L"or @Name='stornvme' or @Name='volmgr' or @Name='Microsoft-Windows-WHEA-Logger' or @Name='Microsoft-Windows-Resource-Exhaustion-Detector'])";
constexpr const wchar_t* kPrograms = L"Provider[@Name='Application Error' or @Name='Application Hang' or @Name='.NET Runtime'] and Level=2";

struct Closed {
    EVT_HANDLE handle;
    explicit Closed(EVT_HANDLE opened) : handle(opened) {}
    ~Closed() {
        if (handle) EvtClose(handle);
    }
    Closed(const Closed&) = delete;
    Closed& operator=(const Closed&) = delete;
};

std::string TextOf(const SYSTEMTIME& time) { return std::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02}.{:03}", time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond, time.wMilliseconds); }

bool Parse(const std::string& text, SYSTEMTIME& time) {
    time = {};
    return std::sscanf(text.c_str(), "%4hu-%2hu-%2hu %2hu:%2hu:%2hu.%3hu", &time.wYear, &time.wMonth, &time.wDay, &time.wHour, &time.wMinute, &time.wSecond, &time.wMilliseconds) == 7;
}

/// The words of the event itself, when Windows has no sentence for it.
std::string ValuesOf(EVT_HANDLE event) {
    const Closed context(EvtCreateRenderContext(0, nullptr, EvtRenderContextUser));
    std::vector<unsigned char> memory(1 << 16);
    DWORD size = 0, count = 0;
    if (!EvtRender(context.handle, event, EvtRenderEventValues, static_cast<DWORD>(memory.size()), memory.data(), &size, &count)) return "";
    std::string text;
    const auto* const values = reinterpret_cast<const EVT_VARIANT*>(memory.data());
    for (DWORD i = 0; i < count; ++i)
        if (values[i].Type == EvtVarTypeString && values[i].StringVal) text += Utf8(values[i].StringVal) + " ";
    return text;
}

/// What has the sentences of each source. To open one takes long, and most events come from a few.
using Publishers = std::map<std::wstring, std::unique_ptr<Closed>>;

WindowsEvent Read(EVT_HANDLE event, EVT_HANDLE context, Publishers& publishers) {
    std::vector<unsigned char> memory(1 << 14);
    DWORD size = 0, count = 0;
    WindowsEvent result;
    if (!EvtRender(context, event, EvtRenderEventValues, static_cast<DWORD>(memory.size()), memory.data(), &size, &count)) return result;
    const auto* const values = reinterpret_cast<const EVT_VARIANT*>(memory.data());
    const std::wstring source = values[EvtSystemProviderName].StringVal;
    const ULONGLONG ticks = values[EvtSystemTimeCreated].FileTimeVal;
    const FILETIME created{static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
    SYSTEMTIME there, here;
    FileTimeToSystemTime(&created, &there);
    SystemTimeToTzSpecificLocalTime(nullptr, &there, &here);
    result.time = TextOf(here), result.source = Utf8(source), result.id = values[EvtSystemEventID].UInt16Val;
    std::unique_ptr<Closed>& publisher = publishers[source];
    if (!publisher) publisher = std::make_unique<Closed>(EvtOpenPublisherMetadata(nullptr, source.c_str(), nullptr, 0, 0));
    std::wstring text(kLongestText, L'\0');
    DWORD used = 0;
    const bool isRead = publisher->handle && EvtFormatMessage(publisher->handle, event, 0, 0, nullptr, EvtFormatMessageEvent, kLongestText, text.data(), &used) && used > 1;
    result.text = OneLine(isRead ? Utf8(std::wstring_view(text).substr(0, used - 1)) : ValuesOf(event));
    return result;
}

void Query(const wchar_t* log, const std::wstring& what, const std::wstring& since, std::vector<WindowsEvent>& events) {
    const std::wstring query = L"*[System[TimeCreated[@SystemTime>='" + since + L"'] and (" + what + L")]]";
    const Closed found(EvtQuery(nullptr, log, query.c_str(), EvtQueryChannelPath | EvtQueryReverseDirection));
    if (!found.handle) return;
    const Closed context(EvtCreateRenderContext(0, nullptr, EvtRenderContextSystem));
    Publishers publishers;
    EVT_HANDLE next[kAtOnce];
    DWORD count = 0;
    for (std::size_t all = 0; all < kMost && EvtNext(found.handle, kAtOnce, next, INFINITE, 0, &count); all += count)
        for (DWORD i = 0; i < count; ++i) {
            const Closed event(next[i]);
            events.push_back(Read(event.handle, context.handle, publishers));
        }
}

} // namespace

std::string TimeText() {
    SYSTEMTIME now;
    GetLocalTime(&now);
    return TextOf(now);
}

std::string TimeBefore(const std::string& time, int seconds) {
    SYSTEMTIME parts;
    FILETIME file;
    if (!Parse(time, parts) || !SystemTimeToFileTime(&parts, &file)) return "";
    const ULONGLONG ticks = ((static_cast<ULONGLONG>(file.dwHighDateTime) << 32) | file.dwLowDateTime) - static_cast<ULONGLONG>(seconds) * 10'000'000;
    file = {static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
    FileTimeToSystemTime(&file, &parts);
    return TextOf(parts);
}

std::vector<WindowsEvent> ReadWindowsLog(const std::string& from) {
    std::vector<WindowsEvent> events;
    SYSTEMTIME here, there;
    if (!Parse(from, here) || !TzSpecificLocalTimeToSystemTime(nullptr, &here, &there)) return events;
    const std::wstring since = std::format(L"{:04}-{:02}-{:02}T{:02}:{:02}:{:02}.{:03}Z", there.wYear, there.wMonth, there.wDay, there.wHour, there.wMinute, there.wSecond, there.wMilliseconds);
    Query(L"System", kSystem, since, events), Query(L"Application", kPrograms, since, events);
    std::ranges::stable_sort(events, {}, &WindowsEvent::time);
    return events;
}

} // namespace next
