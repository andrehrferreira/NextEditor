#include "remote/kept_pipe.h"

namespace next {

/// A keeper is a copy of nexthost, and there is no nexthost on Linux yet. So no keeper has a pipe here, and nobody is at the other end
/// of one. The texts of the messages are with the pipe of Windows, as nobody writes one here.

KeptPipe::KeptPipe(void* pipe) : m_pipe(pipe), m_isRead(nullptr), m_isWritten(nullptr), m_stops(nullptr) {}
KeptPipe::~KeptPipe() = default;

void* KeptPipe::Place(const std::string&, bool) { return nullptr; }
void* KeptPipe::Connect(const std::string&) { return nullptr; }
bool KeptPipe::IsThere(const std::string&) { return false; }

bool KeptPipe::WaitForWindow() { return false; }
std::optional<std::string> KeptPipe::ReadLine() { return {}; }
bool KeptPipe::Write(std::string_view) { return false; }
void KeptPipe::Stop() {}

unsigned long KeptPipe::Window() const { return 0; }
unsigned long KeptPipe::Keeper() const { return 0; }

} // namespace next
