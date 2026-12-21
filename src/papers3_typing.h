#pragma once
#include "YitBestEPD.h"

namespace papers3 {
using TypingDamage = YitDamage;
inline TypingDamage typingDamage(const uint8_t* next, const uint8_t* previous,
                                 int rowBytes, int height) {
    return yit_damage(next, previous, rowBytes, height);
}
} // namespace papers3
