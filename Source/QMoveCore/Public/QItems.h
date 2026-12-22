// Items, pickups, respawn times and powerups (sections 15-18). Deterministic and engine-free: the server
// decides pickups with these rules, the client predicts them with the same code.

#pragma once

#include "QMoveTypes.h"

namespace QMove
{
	enum class ItemCategory : uint8_t
	{
		None,
		Weapon,   // Param = weapon index (gives the weapon and its ammo)
		Ammo,     // Param = weapon index of the ammo type
		Health,   // Param = amount
		Armor,    // Param = amount
		Powerup,  // Param = Powerup bit
		Holdable, // Param = Holdable value
	};

	namespace Holdable
	{
		enum : uint8_t
		{
			None = 0,
			Teleporter = 1,
			Medkit = 2,
		};
	}

	enum class ItemId : uint8_t
	{
		None,
		Shotgun, GrenadeLauncher, RocketLauncher, LightningGun, Railgun, PlasmaGun, Machinegun,
		Bullets, Shells, Grenades, Rockets, Lightning, Slugs, Cells,
		HealthSmall, HealthMedium, HealthLarge, HealthMega,
		ArmorShard, ArmorGreen, ArmorYellow, ArmorRed,
		Quad, Haste, Regeneration, BattleSuit, Invisibility, Flight,
		Teleporter, Medkit,
		Count
	};

	struct ItemDef
	{
		ItemId Id = ItemId::None;
		ItemCategory Category = ItemCategory::None;
		int Param = 0;
		int Quantity = 0;        // ammo for weapons and ammo boxes
		double RespawnMs = 0.0;  // weapons: g_weaponRespawn (FFA / duel), 30 s in team modes
		const char* Name = "";
		const char* ShortName = "";
	};

	QMOVECORE_API const ItemDef& GetItemDef(ItemId Id);

	// The pickup item of a weapon (dropped weapons). None for the gauntlet.
	QMOVECORE_API ItemId WeaponItem(int WeaponIndex);

	// What a pickup can change. Health and armor live in the game code, weapons, ammo and powerups in
	// the movement state (so the client can predict them exactly).
	struct ItemTarget
	{
		int Health = 100;
		int Armor = 0;
		int MaxHealth = 100;     // g_startingHealth; the overheal cap is 2 x MaxHealth
		uint32_t OwnedWeapons = 0;
		int16_t Ammo[NumWeaponSlots] = {};
		uint32_t Powerups = 0;
		uint8_t HoldableItem = 0;
	};

	constexpr int MaxAmmo = 200;
	constexpr double PowerupDurationMs = 30000.0;
	constexpr double FlightDurationMs = 60000.0;
	constexpr double DroppedItemLifetimeMs = 30000.0;

	// Quake III / Quake Live pickup rules: full health can't take medium / large health, 200 ammo can't
	// take more of that ammo, only one holdable at a time, and so on.
	QMOVECORE_API bool CanPickup(const ItemDef& Item, const ItemTarget& Target);

	// Applies the pickup. DroppedAmmo >= 0: a dropped weapon carrying exactly that ammo.
	// Powerup durations are handled by the game (they live on the server clock).
	QMOVECORE_API void ApplyPickup(const ItemDef& Item, ItemTarget& Target, int DroppedAmmo = -1);

	// Respawn time of an item (ms). bTeamMode: weapons respawn after 30 s instead of WeaponRespawnMs.
	QMOVECORE_API double ItemRespawnMs(const ItemDef& Item, bool bTeamMode, double WeaponRespawnMs);

	// Regeneration powerup, once per second (section 18): +15 below the maximum (up to 110 %),
	// then +5 up to the overheal cap.
	QMOVECORE_API int RegenerationTick(int Health, int MaxHealth);

	// Item box: Quake items touch with a 30 x 30 x 30 box around their origin.
	constexpr float ItemHalfSize = 15.f;
	QMOVECORE_API bool PlayerTouchesItem(const Vec3& PlayerMin, const Vec3& PlayerMax, const Vec3& ItemOrigin);
}
