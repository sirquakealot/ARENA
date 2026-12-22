// Item pickup rules, respawn times and regeneration (sections 15-18).

#include "QItems.h"

#include <cstdio>
#include <string>

using namespace QMove;

void Check(const std::string& Name, double Measured, double Expected, double Tolerance, const char* Unit = "");
void CheckTrue(const std::string& Name, bool bCondition, const std::string& Detail = "");

void TestItems()
{
	std::printf("\nItems, pickups, respawn times (Quake III / Quake Live rules)\n");
	const int RL = static_cast<int>(Weapon::RocketLauncher);

	{
		ItemTarget T;
		ApplyPickup(GetItemDef(ItemId::RocketLauncher), T);
		CheckTrue("rocket launcher pickup gives the weapon", (T.OwnedWeapons & WeaponBit(RL)) != 0, "");
		Check("  and 10 rockets", T.Ammo[RL], 10.0, 0.0);
		T.Ammo[RL] = 15;
		ApplyPickup(GetItemDef(ItemId::RocketLauncher), T);
		Check("weapon pickup with 15 rockets already: only +1", T.Ammo[RL], 16.0, 0.0);
		ApplyPickup(GetItemDef(ItemId::RocketLauncher), T, 7);
		Check("dropped rocket launcher carrying 7 rockets: +7", T.Ammo[RL], 23.0, 0.0);
		T.Ammo[RL] = -1;
		ApplyPickup(GetItemDef(ItemId::RocketLauncher), T);
		Check("infinite ammo stays infinite", T.Ammo[RL], -1.0, 0.0);
	}
	{
		ItemTarget T;
		T.Ammo[RL] = 198;
		CheckTrue("rocket box at 198 rockets can be taken", CanPickup(GetItemDef(ItemId::Rockets), T), "");
		ApplyPickup(GetItemDef(ItemId::Rockets), T);
		Check("  ammo is capped at 200", T.Ammo[RL], 200.0, 0.0);
		CheckTrue("rocket box at 200 rockets can't be taken", !CanPickup(GetItemDef(ItemId::Rockets), T), "");
	}
	{
		ItemTarget T;
		T.Health = 100;
		CheckTrue("100/100 health: +25 and +50 can't be taken", !CanPickup(GetItemDef(ItemId::HealthMedium), T) && !CanPickup(GetItemDef(ItemId::HealthLarge), T), "");
		ApplyPickup(GetItemDef(ItemId::HealthSmall), T);
		Check("+5 health goes over the maximum", T.Health, 105.0, 0.0);
		T.Health = 80;
		ApplyPickup(GetItemDef(ItemId::HealthLarge), T);
		Check("+50 health at 80/100 stops at the maximum", T.Health, 100.0, 0.0);
		T.Health = 150;
		ApplyPickup(GetItemDef(ItemId::HealthMega), T);
		Check("mega health at 150/100 stops at the overheal cap", T.Health, 200.0, 0.0);
		T.MaxHealth = 250;
		T.Health = 300;
		ApplyPickup(GetItemDef(ItemId::HealthMega), T);
		Check("user factories (max 250): mega at 300 -> 400 (cap 500)", T.Health, 400.0, 0.0);
	}
	{
		ItemTarget T;
		T.Armor = 190;
		ApplyPickup(GetItemDef(ItemId::ArmorGreen), T);
		Check("armor stacks up to 2 x max health", T.Armor, 200.0, 0.0);
		CheckTrue("armor at the cap can't be taken", !CanPickup(GetItemDef(ItemId::ArmorShard), T), "");
	}
	{
		ItemTarget T;
		ApplyPickup(GetItemDef(ItemId::Medkit), T);
		CheckTrue("only one holdable at a time", T.HoldableItem == Holdable::Medkit && !CanPickup(GetItemDef(ItemId::Teleporter), T), "");
		ApplyPickup(GetItemDef(ItemId::Quad), T);
		CheckTrue("quad sets the powerup bit", (T.Powerups & Powerup::Quad) != 0, "");
	}
	Check("respawn: weapon (FFA, g_weaponRespawn 5)", ItemRespawnMs(GetItemDef(ItemId::Railgun), false, 5000.0), 5000.0, 0.0, "ms");
	Check("respawn: weapon in team modes", ItemRespawnMs(GetItemDef(ItemId::Railgun), true, 5000.0), 30000.0, 0.0, "ms");
	Check("respawn: ammo", ItemRespawnMs(GetItemDef(ItemId::Slugs), false, 5000.0), 40000.0, 0.0, "ms");
	Check("respawn: red armor", ItemRespawnMs(GetItemDef(ItemId::ArmorRed), false, 5000.0), 25000.0, 0.0, "ms");
	Check("respawn: mega health", ItemRespawnMs(GetItemDef(ItemId::HealthMega), false, 5000.0), 35000.0, 0.0, "ms");
	Check("respawn: quad damage", ItemRespawnMs(GetItemDef(ItemId::Quad), false, 5000.0), 120000.0, 0.0, "ms");
	Check("respawn: holdable", ItemRespawnMs(GetItemDef(ItemId::Medkit), false, 5000.0), 60000.0, 0.0, "ms");

	Check("regeneration at 50/100: +15", RegenerationTick(50, 100), 65.0, 0.0);
	Check("regeneration at 105/100: up to 110 %", RegenerationTick(105, 100), 110.0, 0.0);
	Check("regeneration at 110/100: +5", RegenerationTick(110, 100), 115.0, 0.0);
	Check("regeneration at 198/100: up to the overheal cap", RegenerationTick(198, 100), 200.0, 0.0);

	// player box (origin 0, standing) against an item 40 u ahead at floor height + 15
	const Vec3 Min(-15.f, -15.f, -24.f), Max(15.f, 15.f, 32.f);
	CheckTrue("item touch: 29 u away touches, 31 u away doesn't",
		PlayerTouchesItem(Min, Max, Vec3(29.f, 0.f, -9.f)) && !PlayerTouchesItem(Min, Max, Vec3(31.f, 0.f, -9.f)), "");
}
