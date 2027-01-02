#pragma once
#include "nexthost/services/service.h"
#include <cstddef>
#include <string_view>

/// What a work may be, the same for a session, a program of the developer and a colleague of the team. What is wrong is thrown, with a
/// text that says what to do.
namespace next::services {

/// A work that makes files: its prompt or its pictures, the size, the voice, the seconds and how many.
void CheckMaking(const Work& work, size_t pictures, int count);
/// A question to a model or to the judge, with so many files. The texts of the files are not looked at. Gives how many bytes of words it
/// has: the files may have what is left of kMostText.
size_t CheckAsking(const Work& work, size_t files);
/// Words that go to a service: not too many, and nothing that looks like a key.
void CheckWords(std::string_view words);

} // namespace next::services
