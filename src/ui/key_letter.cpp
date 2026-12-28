#include "ui/key_letter.h"
#include <windows.h>

namespace next {

unsigned int LetterAtPlace(unsigned int place) {
    constexpr UINT kIsDead = 0x80000000;
    return MapVirtualKeyW(MapVirtualKeyW(place, MAPVK_VSC_TO_VK), MAPVK_VK_TO_CHAR) & ~kIsDead;
}

} // namespace next
