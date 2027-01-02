#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <io.h>
#include <string>
#include <windows.h>

/// For tests/test_run_keeper.py: the program that the keeper runs.
///   print <bytes>        that many bytes of a pattern that tells where each of them stood
///   bytes <hex>          exactly these bytes
///   limits               what Windows says of the job that holds it
///   tree <file>          starts one that starts one; each of the three writes its id to the file and waits
///   code <number>        ends with that code
namespace {

void StartSelf(const std::string& arguments) {
    char self[MAX_PATH];
    GetModuleFileNameA(nullptr, self, MAX_PATH);
    std::string line = "\"" + std::string(self) + "\" " + arguments;
    STARTUPINFOA startup{.cb = sizeof startup};
    PROCESS_INFORMATION made{};
    if (!CreateProcessA(self, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &made)) std::exit(9);
    CloseHandle(made.hThread);
    CloseHandle(made.hProcess);
}

void SayLimits() {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    JOBOBJECT_CPU_RATE_CONTROL_INFORMATION rate{};
    if (!QueryInformationJobObject(nullptr, JobObjectExtendedLimitInformation, &limits, sizeof limits, nullptr)) std::exit(9);
    if (!QueryInformationJobObject(nullptr, JobObjectCpuRateControlInformation, &rate, sizeof rate, nullptr)) rate = {};
    MEMORYSTATUSEX memory{.dwLength = sizeof memory};
    GlobalMemoryStatusEx(&memory);
    std::printf("{\"flags\": %lu, \"programs\": %lu, \"priority\": %lu, \"memory\": %llu, \"physical\": %llu, \"rateFlags\": %lu, \"rate\": %lu, \"own\": %lu}",
        limits.BasicLimitInformation.LimitFlags, limits.BasicLimitInformation.ActiveProcessLimit, limits.BasicLimitInformation.PriorityClass,
        static_cast<unsigned long long>(limits.JobMemoryLimit), static_cast<unsigned long long>(memory.ullTotalPhys), rate.ControlFlags,
        rate.ControlFlags ? rate.CpuRate : 0, GetPriorityClass(GetCurrentProcess()));
}

void Print(unsigned long long bytes) {
    static char block[1 << 16];
    char line[17];
    for (unsigned long long at = 0; at < bytes;) {
        size_t length = 0;
        // Lines of 16 bytes, each the place where it begins.
        for (; length < sizeof block && at < bytes; ++length, ++at) {
            if (at % 16 == 0) std::snprintf(line, sizeof line, "%015llu\n", at);
            block[length] = line[at % 16];
        }
        std::fwrite(block, 1, length, stdout);
    }
}

} // namespace

int main(int count, char** values) {
    _setmode(_fileno(stdout), _O_BINARY);
    const std::string what = count > 1 ? values[1] : "";
    if (what == "print" && count > 2) {
        Print(std::strtoull(values[2], nullptr, 10));
    } else if (what == "bytes" && count > 2) {
        for (const char* hex = values[2]; hex[0] && hex[1]; hex += 2) std::fputc(static_cast<int>(std::strtoul(std::string(hex, 2).c_str(), nullptr, 16)), stdout);
    } else if (what == "limits") {
        SayLimits();
    } else if (what == "tree" && count > 2) {
        const std::string file = values[2];
        const int below = count > 3 ? std::atoi(values[3]) : 2;
        std::FILE* out = std::fopen(file.c_str(), "ab");
        if (!out) return 9;
        std::fprintf(out, "%lu\n", GetCurrentProcessId());
        std::fclose(out);
        if (below) StartSelf("tree \"" + file + "\" " + std::to_string(below - 1));
        Sleep(600000);
    } else if (what == "code" && count > 2) {
        return static_cast<int>(std::strtoul(values[2], nullptr, 10));
    }
    return 0;
}
