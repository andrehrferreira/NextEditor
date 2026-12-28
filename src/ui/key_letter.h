#pragma once

namespace next {

/// The sign that the key at this place has on the keyboard in use, as a letter of Unicode. 0 when it has none. A place is the
/// number that the keyboard sends, such as 0x29 for the one left of 1.
unsigned int LetterAtPlace(unsigned int place);

} // namespace next
