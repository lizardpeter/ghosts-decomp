// enhanced/bgame/bg_pmove.cpp: Pmove with exact weapon delays (records/patches.tsv P0090). The code is
// src/bgame/bg_pmove.cpp's; each step it runs is followed by BG_TakeWeaponTimeLeftOver.

#include "bgame/bg_public.h"
#include "enhanced/exact_weapon_time.h"

static void PmoveSingleExact(pmove_t *pm)
{
	PmoveSingle(pm);
	BG_TakeWeaponTimeLeftOver(pm);
}

#define PmoveSingle PmoveSingleExact
#include "../../src/bgame/bg_pmove.cpp"
