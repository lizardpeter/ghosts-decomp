// bgame/bg_weapons_ammo.cpp
//
// Which ammunition and clip a weapon uses, shared game code: names, prototypes and line numbers from the PS4
// dedicated server (iw6_ds_ps4); the Microsoft Store build (iw6mp64_MSStore_ship) has the same code.

#include "bgame/bg_weapons.h"

#define IW6_SOURCE "bgame/bg_weapons_ammo.cpp"

#define AMMO_ALTERNATE 0x100000000ULL  // the alternate mode has ammunition of its own (name unknown)

bool BG_HasUnderbarrelAmmo(Weapon weapon);  // bgame/bg_weapons_util.cpp
bool BG_AltSharesAmmo(Weapon weapon);

// The weapon itself as the key of its own ammunition, apart for an alternate mode that doesn't share it; inlined
static inline unsigned long long BG_OwnAmmoKey(Weapon weapon, bool isAlternate)
{
	const unsigned long long key = weapon.data;
	if (!isAlternate || !BG_HasUnderbarrelAmmo(weapon))
		return key;
	const unsigned int index = weapon.data & 0xFF;
	if (index && !bg_weaponCompleteDefs[index]->altWeapon && bg_weaponDefs[index] && !bg_weaponDefs[index]->oldWeapon
		&& BG_AltSharesAmmo(weapon))
		return key;
	return key | AMMO_ALTERNATE;
}

// PS4 1400940D0 (bgame/bg_weapons_ammo.cpp:9), Store 1402852F0
unsigned long long BG_AmmoForWeapon(const Weapon weapon, bool isAlternate)
{
	const int ammo = bg_weaponDefs[BG_DefWeaponIndex(weapon, isAlternate)]->iAmmoIndex;
	return ammo ? (unsigned long long)(long long)ammo : BG_OwnAmmoKey(weapon, isAlternate);
}

// PS4 1400941C0 (bgame/bg_weapons_ammo.cpp:45), Store 1402853F0
unsigned long long BG_ClipForWeapon(const Weapon weapon, bool isAlternate)
{
	const int clip = bg_weaponDefs[BG_DefWeaponIndex(weapon, isAlternate)]->iClipIndex;
	return clip ? (unsigned long long)(long long)clip : BG_OwnAmmoKey(weapon, isAlternate);
}

// PS4 140094BB0 (bgame/bg_weapons_ammo.cpp:74), Store 1402860E0
int BG_WeaponIsClipOnly(Weapon weapon, bool isAlternate)
{
	return bg_weaponDefs[BG_DefWeaponIndex(weapon, isAlternate)]->clipOnly;
}

// PS4 140094EA0 (bgame/bg_weapons_ammo.cpp:475), Store 140286370
int PM_WeaponClipEmpty(const playerState_s *ps, PlayerHandIndex hand)
{
	const bool isAlternate = ps && (ps->weapCommon_weapFlags & PWF_ALT_MODE);
	const unsigned long long clip = BG_ClipForWeapon(ps->weapCommon_weapon, isAlternate);
	int ammo = 0;
	for (int i = 0; i < MAX_AMMO_SLOTS; ++i)
	{
		if (ps->weapCommon_ammoInClip[i].clipIndex == clip)
		{
			ammo = ps->weapCommon_ammoInClip[i].ammoCount[hand];
			break;
		}
	}
	return ammo == 0;
}
