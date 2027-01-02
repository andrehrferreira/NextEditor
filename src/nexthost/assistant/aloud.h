#pragma once
#include "nexthost/assistant/open_questions.h"
#include "nexthost/assistant/phrase.h"

namespace next {

/// What the voice says where the bar shows more: one short sentence for each window, the ones that need the person first.
Phrase WindowsAloud(const std::vector<HostWindow>& windows);
/// Whose question came. It is read on the bar, because only what was seen can be answered.
Phrase QuestionAloud(const OpenQuestion& question);

} // namespace next
