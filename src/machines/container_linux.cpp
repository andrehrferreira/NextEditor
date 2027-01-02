#if !defined(_WIN32)

#include "machines/container.h"
#include "platform/files.h"

namespace next {

struct ContainerWork::State {};

void ContainerWork::Start(ContainerDeed, const ContainerPlaces&, bool) {}
std::string ContainerWork::TakeText() { return {}; }
std::optional<ContainerQuestion> ContainerWork::Question() const { return std::nullopt; }
void ContainerWork::Answer(ContainerAnswer) {}
std::optional<ReadyContainer> ContainerWork::TakeReady() { return std::nullopt; }
bool ContainerWork::IsOver() const { return true; }
std::string ContainerWork::Problem() const { return "Containers are not enabled on Linux yet"; }
bool ContainerWork::WasRefused() const { return false; }
void ContainerWork::Stop() {}

std::string NumberOfProject(const std::filesystem::path& project) { return NameOfFolder(project); }
std::string NameOfContainer(const std::filesystem::path& project, const std::filesystem::path& file) {
    return file.empty() ? PathText(project.filename()) : PathText(file.filename());
}
Arguments TerminalArguments(const ReadyContainer&, const std::string&) { return {}; }

} // namespace next

#endif
