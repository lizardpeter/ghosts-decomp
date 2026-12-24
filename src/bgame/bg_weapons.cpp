// bgame/bg_weapons.cpp
//
// The weapon state machine's timing, shared game code (client prediction and server): names, prototypes and line
// numbers from the PS4 dedicated server (iw6_ds_ps4); the code follows the Microsoft Store build
// (iw6mp64_MSStore_ship), which adds a fourth argument to PM_GetWeaponFireButton (the swapped triggers of a second gun)
// and inlines WeaponTimeModifiers, WeaponUsesBurstCooldown and BG_ShotLimitReached into PM_Weapon_WeaponTimeAdjust.

#include <math.h>

#include "bgame/bg_public.h"
#include "bgame/bg_weapons.h"
#include "qcommon/dvar.h"

#define IW6_SOURCE "bgame/bg_weapons.cpp"

#define BUTTON_ATTACK 0x1
#define BUTTON_ATTACK_LEFT 0x80000
#define BUTTON_KEEP_TRIGGERS 0x40000000   // the second gun's triggers aren't swapped (name unknown)
#define PWF_DOUBLE_BARREL_BOTH 0x100      // name unknown
#define PWF_OFFHAND_UNDERBARREL 0x80000   // an underbarrel launcher fires as off-hand (name unknown)
#define PERK_FASTRELOAD_BIT 0x2           // playerState_s::perks[0]
#define PERK_RATEOFFIRE_BIT 0x4

extern const dvar_t *perk_weapReloadMultiplier;  // bgame/bg_perks.cpp
extern const dvar_t *perk_weapRateMultiplier;

weapFireType_t BG_GetWeaponFireType(Weapon weapon, bool isAlternate);
weapType_t BG_GetWeaponType(Weapon weapon, bool isAlternate);
float BG_GetBurstFireCooldown(Weapon weapon, bool isAlternate);
bool BG_InheritsPerks(Weapon weapon, bool isAlternate);
unsigned long long BG_AmmoForWeapon(Weapon weapon, bool isAlternate);
int PM_WeaponClipEmpty(const playerState_s *ps, PlayerHandIndex hand);
void PM_BeginWeaponReload(playerState_s *ps, pmove_t *pm, unsigned int *holdrand, PlayerHandIndex hand);
void PM_Weapon_OffHandEnd(pmove_t *pm, playerState_s *ps);

static inline bool PS_UsingAlternate(const playerState_s *ps)
{
	return ps && (ps->weapCommon_weapFlags & PWF_ALT_MODE) != 0;
}

// Back to the idle animation, unless it plays already; inlined
static inline void PM_ContinueIdleAnim(playerState_s *ps, PlayerHandIndex hand)
{
	const int anim = ps->weapState[hand].weapAnim;
	if ((anim & ~WEAPANIM_TOGGLE) && ps->pm_type < 7)
		ps->weapState[hand].weapAnim = ~anim & WEAPANIM_TOGGLE;
}

// PS4 14008A030, Store 14027B4B0
int BG_GetAmmoInClipForWeapon(const playerState_s *ps, Weapon weapon, bool isAlternate, PlayerHandIndex hand)
{
	const unsigned long long clip = BG_ClipForWeapon(weapon, isAlternate);
	for (int i = 0; i < MAX_AMMO_SLOTS; ++i)
	{
		if (ps->weapCommon_ammoInClip[i].clipIndex == clip)
			return ps->weapCommon_ammoInClip[i].ammoCount[hand];
	}
	return 0;
}

// PS4 14008A0E0 (bgame/bg_weapons.cpp:601), Store 14027B510
int BG_GetAmmoNotInClip(const playerState_s *ps, Weapon weapon, bool isAlternate)
{
	const unsigned long long ammo = BG_AmmoForWeapon(weapon, isAlternate);
	for (int i = 0; i < MAX_AMMO_SLOTS; ++i)
	{
		if (ps->weapCommon_ammoNotInClip[i].ammoType == ammo)
			return ps->weapCommon_ammoNotInClip[i].ammoCount;
	}
	return 0;
}

// PS4 14008F650 (bgame/bg_weapons.cpp:1468), Store 140280FE0
void PM_Weapon_FinishRechamber(playerState_s *ps, PlayerHandIndex hand)
{
	PM_ContinueIdleAnim(ps, hand);
	ps->weapState[hand].weaponState = WEAPON_READY;
}

// PS4 14008A430 (bgame/bg_weapons.cpp:3101), Store 14027B810. Whether the trigger has fired all it can in one pull
int BG_ShotLimitReached(const playerState_s *ps, Weapon weapon, PlayerHandIndex hand)
{
	unsigned int limit;
	switch (BG_GetWeaponFireType(weapon, PS_UsingAlternate(ps)))
	{
	case WEAPON_FIRETYPE_SINGLESHOT:
	case WEAPON_FIRETYPE_DOUBLEBARREL:
		limit = 1;
		break;
	case WEAPON_FIRETYPE_BURSTFIRE2:
		limit = 2;
		break;
	case WEAPON_FIRETYPE_BURSTFIRE3:
		limit = 3;
		break;
	case WEAPON_FIRETYPE_BURSTFIRE4:
		limit = 4;
		break;
	default:
		return 0;
	}
	return ps->weapState[hand].weaponShotCount >= limit;
}

// PS4 14008AA90 (bgame/bg_weapons.cpp:3135), Store 14027BAB0. Whether a burst has shots left to fire
bool BurstFirePending(playerState_s *ps, PlayerHandIndex hand)
{
	if (!(ps->weapCommon_weapon.data & 0xFF))
		return false;
	const bool isAlternate = (ps->weapCommon_weapFlags & PWF_ALT_MODE) != 0;
	return BG_GetAmmoInClipForWeapon(ps, ps->weapCommon_weapon, isAlternate, hand)
		&& BG_GetWeaponFireType(ps->weapCommon_weapon, isAlternate) != WEAPON_FIRETYPE_FULLAUTO
		&& ps->weapState[hand].weaponShotCount
		&& !BG_ShotLimitReached(ps, ps->weapCommon_weapon, hand);
}

// PS4 14008BC50 (bgame/bg_weapons.cpp:3553, without the last argument), Store 14027CC90. The button that fires a
// hand's gun. With two guns the Store build swaps them, unless keepTriggers is set.
int PM_GetWeaponFireButton(const playerState_s *ps, Weapon weapon, PlayerHandIndex hand, int keepTriggers)
{
	const bool isAlternate = PS_UsingAlternate(ps);
	const WeaponDef *weapDef = bg_weaponDefs[BG_DefWeaponIndex(weapon, isAlternate)];  // BG_WeaponDef, inlined
	if (BG_GetWeaponType(weapon, isAlternate) == WEAPTYPE_GRENADE && weapDef->hasDetonator)
		return BUTTON_ATTACK_LEFT;
	if (!keepTriggers && ps->weapCommon_lastWeaponHand == WEAPON_HAND_LEFT)
		return hand == WEAPON_HAND_RIGHT ? BUTTON_ATTACK_LEFT : BUTTON_ATTACK;
	return hand == WEAPON_HAND_RIGHT ? BUTTON_ATTACK : BUTTON_ATTACK_LEFT;
}

// PS4 140093F20 (bgame/bg_weapons.cpp:3225), inlined in the Store build: a step's milliseconds as the fast-reload and
// rate-of-fire perks speed them up, rounded to whole milliseconds every step
static inline int WeaponTimeModifiers(const playerState_s *ps, int msec, PlayerHandIndex hand)
{
	const PlayerActiveWeaponState *state = &ps->weapState[hand];
	const dvar_t *multiplier;
	if (state->weaponState >= WEAPON_RELOADING && state->weaponState <= WEAPON_RELOAD_END && (ps->perks[0] & PERK_FASTRELOAD_BIT)
		&& BG_InheritsPerks(ps->weapCommon_weapon, (ps->weapCommon_weapFlags & PWF_ALT_MODE) != 0))
		multiplier = perk_weapReloadMultiplier;
	else if ((state->weaponState == WEAPON_FIRING || state->weaponState == WEAPON_RECHAMBERING) && (ps->perks[0] & PERK_RATEOFFIRE_BIT))
		multiplier = perk_weapRateMultiplier;
	else
		return msec;
	const float scale = multiplier->current.value;
	if (scale == 0.0f)
		return state->weaponTime >= state->weaponDelay ? state->weaponTime : state->weaponDelay;
	return (int)floor((double)((float)msec / scale + 0.5f));
}

// PS4 140094010 (bgame/bg_weapons.cpp:3165), inlined in the Store build
static inline bool WeaponUsesBurstCooldown(Weapon weapon, bool isAlternate)
{
	if (!(weapon.data & 0xFF))
		return false;
	const weapFireType_t fireType = BG_GetWeaponFireType(weapon, isAlternate);
	return fireType >= WEAPON_FIRETYPE_BURSTFIRE_FIRST && fireType <= WEAPON_FIRETYPE_BURSTFIRE_LAST;
}

// PS4 140093450 (bgame/bg_weapons.cpp:3271), Store 140284D50. Takes the step's time off a hand's timers. Returns 1
// when the delayed action (weaponDelay) is due in this step. What a step has left when a timer runs out is lost.
int PM_Weapon_WeaponTimeAdjust(pmove_t *pm, pml_t *pml, PlayerHandIndex hand)
{
	playerState_s *ps = pm->ps;
	PlayerActiveWeaponState *state = &ps->weapState[hand];

	if (state->weaponRestrictKickTime > 0)
	{
		const int left = state->weaponRestrictKickTime - pml->msec;
		state->weaponRestrictKickTime = left >= 0 ? left : 0;
	}

	const int msec = WeaponTimeModifiers(ps, pml->msec, hand);
	if (state->weaponTime == 0)
	{
		state->weaponShotCount = 0;
	}
	else
	{
		state->weaponTime -= msec;
		if (state->weaponTime <= 0)
		{
			const bool isAlternate = (ps->weapCommon_weapFlags & PWF_ALT_MODE) != 0;
			if (state->weaponState == WEAPON_FIRING && WeaponUsesBurstCooldown(ps->weapCommon_weapon, isAlternate)
				&& !BurstFirePending(ps, hand))
			{
				state->weaponTime = (int)floor((double)(BG_GetBurstFireCooldown(ps->weapCommon_weapon, isAlternate) + 0.5f));
				PM_ContinueIdleAnim(ps, hand);
				state->weaponState = WEAPON_READY;
				return 0;
			}
			if ((ps->weapCommon_weapFlags & PWF_OFFHAND_UNDERBARREL) && state->weaponState == WEAPON_FIRING)
			{
				if (PM_WeaponClipEmpty(ps, hand) && BG_GetAmmoNotInClip(ps, ps->weapCommon_weapon, true))
				{
					PM_BeginWeaponReload(ps, pm, &pml->holdrand, hand);
					return 0;
				}
				state->weaponShotCount = 0;
				PM_Weapon_OffHandEnd(pm, ps);
				return 0;
			}

			// a trigger still held after its last shot, or a grenade held in the hand, waits a millisecond at a time
			const WeaponDef *weapDef = BG_WeaponDef(ps->weapCommon_weapon, isAlternate);
			bool waitForRelease = !(state->weapHandFlags & PWHF_TRIGGER_PULLED)
				&& BG_ShotLimitReached(ps, ps->weapCommon_weapon, hand);
			const bool holdingGrenade = BG_GetWeaponType(ps->weapCommon_weapon, isAlternate) == WEAPTYPE_GRENADE
				&& weapDef->holdButtonToThrow;
			const int fireButton = PM_GetWeaponFireButton(ps, ps->weapCommon_weapon, hand, pm->cmd.buttons & BUTTON_KEEP_TRIGGERS);
			unsigned int held = pm->cmd.buttons & fireButton;
			if ((ps->weapCommon_weapon.data & 0xFF)
				&& BG_GetWeaponFireType(ps->weapCommon_weapon, isAlternate) == WEAPON_FIRETYPE_DOUBLEBARREL
				&& ps->weapCommon_lastWeaponHand != WEAPON_HAND_LEFT)
			{
				if (ps->weapCommon_weapFlags & PWF_DOUBLE_BARREL_BOTH)
				{
					if (held)
						waitForRelease = false;
				}
				else if (pm->cmd.buttons & BUTTON_ATTACK_LEFT)
				{
					waitForRelease = false;
				}
				held |= pm->cmd.buttons & BUTTON_ATTACK_LEFT;
			}

			if (!(state->weaponState >= WEAPON_OFFHAND_INIT && state->weaponState <= WEAPON_OFFHAND_END)
				&& (waitForRelease || holdingGrenade) && held && ps->weapCommon_weapon.data == pm->cmd.weapon
				&& BG_GetAmmoInClipForWeapon(ps, ps->weapCommon_weapon, isAlternate, hand))
			{
				state->weaponTime = 1;
				if (state->weaponState >= WEAPON_RELOADING && state->weaponState <= WEAPON_RELOAD_END)
				{
					state->weaponTime = 0;
					state->weaponShotCount = 0;
				}
				else if (state->weaponState == WEAPON_RECHAMBERING)
				{
					PM_Weapon_FinishRechamber(ps, hand);
				}
				else if (state->weaponState == WEAPON_FIRING
					|| (state->weaponState >= WEAPON_MELEE_WAIT_FOR_RESULT && state->weaponState <= WEAPON_MELEE_END))
				{
					PM_ContinueIdleAnim(ps, hand);
					state->weaponState = WEAPON_READY;
				}
			}
			else
			{
				if ((!(pm->cmd.buttons & fireButton) || (state->weapHandFlags & PWHF_TRIGGER_PULLED)) && !BurstFirePending(ps, hand))
					state->weaponShotCount = 0;
				state->weaponTime = 0;
			}
		}
	}

	if (state->weaponDelay != 0)
	{
		const int left = state->weaponDelay - msec;
		state->weaponDelay = left >= 0 ? left : 0;
		if (state->weaponDelay == 0)
			return 1;
	}
	return 0;
}
