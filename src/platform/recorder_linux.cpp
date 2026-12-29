#include "platform/recorder.h"

namespace next {

/// There is no recorder on Linux yet. A window leaves no file of it, so nothing looks for one, and the reports say that they have none.
struct Recorder::State {};

Recorder::Recorder() = default;
Recorder::~Recorder() = default;

void Recorder::Open(const std::filesystem::path&, const std::string&, const Pace&, void*, void*) {}
void Recorder::Write(std::string_view, std::string_view) {}
void Recorder::Close(bool) {}

std::filesystem::path RecorderFolder(const std::filesystem::path& reports) { return reports / "recorder"; }
std::vector<std::string> ReadRecorder(const std::filesystem::path&) { return {}; }
std::map<unsigned long, std::string> CommandsOpen(const std::vector<std::string>&) { return {}; }

} // namespace next
