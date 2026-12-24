// enhanced/bgame/bg_weapons.cpp: weapon delays that take exactly as long as they should (records/patches.tsv P0090).
//
// The original (src/bgame/bg_weapons.cpp) takes a step's milliseconds off weaponTime and drops what is left of the
// step when the delay runs out, so every delay lasts until the end of a movement step: with P0016's 5 ms commands a
// 63 ms weapon fires every 65 ms, and every 50 ms for a bot (B0170). And a perk's faster time is rounded to a whole
// millisecond every step: rate of fire (0.75) turns 5 ms into 7 instead of 6.67, 5% too fast (B0171). Here:
// - what is left of the step is taken off the delay that starts in the same step (BG_TakeWeaponTimeLeftOver, run by
//   the enhanced Pmove after the step);
// - the scaled milliseconds of a step are the difference of the scaled times at its two ends, so they add up to the
//   exact time at any step length.
// Both follow from the player state and the command alone, so the client's replays and the server count the same way;
// they have to run the same build (the wire version of a direct game says so).

#include <math.h>

#include "bgame/bg_public.h"
#include "bgame/bg_weapons.h"
#include "enhanced/exact_weapon_time.h"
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
bool BurstFirePending(playerState_s *ps, PlayerHandIndex hand);
void PM_Weapon_FinishRechamber(playerState_s *ps, PlayerHandIndex hand);
int BG_GetAmmoInClipForWeapon(const playerState_s *ps, Weapon weapon, bool isAlternate, PlayerHandIndex hand);
int BG_GetAmmoNotInClip(const playerState_s *ps, Weapon weapon, bool isAlternate);
int PM_GetWeaponFireButton(const playerState_s *ps, Weapon weapon, PlayerHandIndex hand, int keepTriggers);

// What a step had left when a hand's delay ran out, and its weaponDelay after the step's time was taken off. By who
// runs the step (the client's prediction and the server are two threads) and hand; used within one step only.
struct WeaponTimeLeftOver
{
	int msec;
	int weaponDelay;
};
static WeaponTimeLeftOver s_leftOver[2][NUM_WEAPON_HANDS];

static WeaponTimeLeftOver *LeftOver(const pmove_t *pm)
{
	return s_leftOver[pm->handler != 0];
}

static inline int AtLeastOne(int msec)
{
	return msec > 1 ? msec : 1;
}

void BG_TakeWeaponTimeLeftOver(pmove_t *pm)
{
	for (int hand = 0; hand < NUM_WEAPON_HANDS; ++hand)
	{
		WeaponTimeLeftOver *leftOver = &LeftOver(pm)[hand];
		PlayerActiveWeaponState *state = &pm->ps->weapState[hand];
		if (leftOver->msec > 0 && state->weaponTime > 1)  // 1: waiting for the trigger, or the least a delay can be
		{
			state->weaponTime = AtLeastOne(state->weaponTime - leftOver->msec);
			if (state->weaponDelay > 0 && state->weaponDelay != leftOver->weaponDelay)  // started with it
				state->weaponDelay = AtLeastOne(state->weaponDelay - leftOver->msec);
		}
		leftOver->msec = 0;
	}
}

// A time as a perk speeds it up, to the nearest millisecond
static long long ScaledTime(int time, double multiplier)
{
	return (long long)floor((double)time / multiplier + 0.5);
}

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

// A step's milliseconds as the fast-reload and rate-of-fire perks speed them up; time is the step's end
static inline int WeaponTimeModifiers(const playerState_s *ps, int time, int msec, PlayerHandIndex hand)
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
	if (!(scale >= 0.01f))
		return (int)floor((double)((float)msec / scale + 0.5f));  // no time to add up
	return (int)(ScaledTime(time, scale) - ScaledTime(time - msec, scale));
}

// PS4 140094010 (bgame/bg_weapons.cpp:3165), inlined in the Store build
static inline bool WeaponUsesBurstCooldown(Weapon weapon, bool isAlternate)
{
	if (!(weapon.data & 0xFF))
		return false;
	const weapFireType_t fireType = BG_GetWeaponFireType(weapon, isAlternate);
	return fireType >= WEAPON_FIRETYPE_BURSTFIRE_FIRST && fireType <= WEAPON_FIRETYPE_BURSTFIRE_LAST;
}

// Store 140284D50 (src/bgame/bg_weapons.cpp), enhanced. Takes the step's time off a hand's timers. Returns 1 when the
// delayed action (weaponDelay) is due in this step. What a step has left when a delay runs out is kept.
int PM_Weapon_WeaponTimeAdjust(pmove_t *pm, pml_t *pml, PlayerHandIndex hand)
{
	playerState_s *ps = pm->ps;
	PlayerActiveWeaponState *state = &ps->weapState[hand];

	if (state->weaponRestrictKickTime > 0)
	{
		const int left = state->weaponRestrictKickTime - pml->msec;
		state->weaponRestrictKickTime = left >= 0 ? left : 0;
	}

	const int msec = WeaponTimeModifiers(ps, pm->cmd.serverTime, pml->msec, hand);
	if (state->weaponTime == 0)
	{
		state->weaponShotCount = 0;
	}
	else
	{
		const bool waiting = state->weaponTime == 1 && state->weaponState == WEAPON_READY;  // for the trigger: no delay
		state->weaponTime -= msec;
		if (state->weaponTime <= 0)
		{
			LeftOver(pm)[hand].msec = waiting ? 0 : -state->weaponTime;
			LeftOver(pm)[hand].weaponDelay = state->weaponDelay > msec ? state->weaponDelay - msec : 0;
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
