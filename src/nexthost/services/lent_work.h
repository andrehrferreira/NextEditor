#pragma once
#include "nexthost/services/service.h"
#include <cstddef>
#include <string>
#include <string_view>

/// What a colleague of the team asks a service of this PC for, as the file that goes between the PCs. It has no place for a key, an
/// address or a model: the person who lends chose those. See docs/specs/team-network.md, "AI services of others".
namespace next::services {

/// The most bytes of the file. The words in it are at most kMostText, which JSON can write longer.
inline constexpr size_t kMostWorkFile = 1 << 20;

struct LentWork {
    Work work;
    /// How many are made of it, and for the judge how many questions it has.
    int count = 1;
};

/// The file, without the pictures: they are files of their own. Only what this kind of work uses is in it.
std::string WriteWork(const Work& work, int count);
/// Reads what another PC wrote, for a request with so many pictures. Throws why when a member is not one of this kind, has another type
/// or is not what a session of this PC could ask for.
LentWork ReadWork(std::string_view bytes, Kind kind, size_t pictures);

} // namespace next::services
