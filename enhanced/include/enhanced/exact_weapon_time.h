// enhanced/include/enhanced/exact_weapon_time.h: weapon delays that take exactly as long as they should (P0090;
// enhanced/bgame/bg_weapons.cpp, enhanced/bgame/bg_pmove.cpp).
#pragma once

struct pmove_t;

// After a movement step: a delay that started in the step started when the last one ran out, not at the step's end
void BG_TakeWeaponTimeLeftOver(pmove_t *pm);
