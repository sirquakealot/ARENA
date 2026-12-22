#include "QItems.h"

#include <algorithm>

namespace QMove
{
	namespace
	{
		constexpr double WeaponTeamRespawnMs = 30000.0;

		ItemDef Make(ItemId Id, ItemCategory Category, int Param, int Quantity, double RespawnMs, const char* Name, const char* ShortName)
		{
			ItemDef D;
			D.Id = Id;
			D.Category = Category;
			D.Param = Param;
			D.Quantity = Quantity;
			D.RespawnMs = RespawnMs;
			D.Name = Name;
			D.ShortName = ShortName;
			return D;
		}

		int WeaponIndex(Weapon W) { return static_cast<int>(W); }
	}

	const ItemDef& GetItemDef(ItemId Id)
	{
		// quantities and respawn times: sections 15-18 (Quake III / Quake Live)
		static const ItemDef Table[] = {
			Make(ItemId::None, ItemCategory::None, 0, 0, 0.0, "", ""),
			Make(ItemId::Shotgun, ItemCategory::Weapon, WeaponIndex(Weapon::Shotgun), 10, 0.0, "Shotgun", "SG"),
			Make(ItemId::GrenadeLauncher, ItemCategory::Weapon, WeaponIndex(Weapon::GrenadeLauncher), 10, 0.0, "Grenade Launcher", "GL"),
			Make(ItemId::RocketLauncher, ItemCategory::Weapon, WeaponIndex(Weapon::RocketLauncher), 10, 0.0, "Rocket Launcher", "RL"),
			Make(ItemId::LightningGun, ItemCategory::Weapon, WeaponIndex(Weapon::LightningGun), 100, 0.0, "Lightning Gun", "LG"),
			Make(ItemId::Railgun, ItemCategory::Weapon, WeaponIndex(Weapon::Railgun), 10, 0.0, "Railgun", "RG"),
			Make(ItemId::PlasmaGun, ItemCategory::Weapon, WeaponIndex(Weapon::PlasmaGun), 50, 0.0, "Plasma Gun", "PG"),
			Make(ItemId::Machinegun, ItemCategory::Weapon, WeaponIndex(Weapon::Machinegun), 40, 0.0, "Machinegun", "MG"),
			Make(ItemId::Bullets, ItemCategory::Ammo, WeaponIndex(Weapon::Machinegun), 50, 40000.0, "Bullets", "bullets"),
			Make(ItemId::Shells, ItemCategory::Ammo, WeaponIndex(Weapon::Shotgun), 10, 40000.0, "Shells", "shells"),
			Make(ItemId::Grenades, ItemCategory::Ammo, WeaponIndex(Weapon::GrenadeLauncher), 5, 40000.0, "Grenades", "grenades"),
			Make(ItemId::Rockets, ItemCategory::Ammo, WeaponIndex(Weapon::RocketLauncher), 5, 40000.0, "Rockets", "rockets"),
			Make(ItemId::Lightning, ItemCategory::Ammo, WeaponIndex(Weapon::LightningGun), 60, 40000.0, "Lightning", "lightning"),
			Make(ItemId::Slugs, ItemCategory::Ammo, WeaponIndex(Weapon::Railgun), 10, 40000.0, "Slugs", "slugs"),
			Make(ItemId::Cells, ItemCategory::Ammo, WeaponIndex(Weapon::PlasmaGun), 30, 40000.0, "Cells", "cells"),
			Make(ItemId::HealthSmall, ItemCategory::Health, 5, 0, 35000.0, "5 Health", "+5"),
			Make(ItemId::HealthMedium, ItemCategory::Health, 25, 0, 35000.0, "25 Health", "+25"),
			Make(ItemId::HealthLarge, ItemCategory::Health, 50, 0, 35000.0, "50 Health", "+50"),
			Make(ItemId::HealthMega, ItemCategory::Health, 100, 0, 35000.0, "Mega Health", "MH"),
			Make(ItemId::ArmorShard, ItemCategory::Armor, 5, 0, 25000.0, "Armor Shard", "shard"),
			Make(ItemId::ArmorGreen, ItemCategory::Armor, 25, 0, 25000.0, "Green Armor", "GA"),
			Make(ItemId::ArmorYellow, ItemCategory::Armor, 50, 0, 25000.0, "Yellow Armor", "YA"),
			Make(ItemId::ArmorRed, ItemCategory::Armor, 100, 0, 25000.0, "Red Armor", "RA"),
			Make(ItemId::Quad, ItemCategory::Powerup, Powerup::Quad, 0, 120000.0, "Quad Damage", "Quad"),
			Make(ItemId::Haste, ItemCategory::Powerup, Powerup::Haste, 0, 120000.0, "Haste", "Haste"),
			Make(ItemId::Regeneration, ItemCategory::Powerup, Powerup::Regeneration, 0, 120000.0, "Regeneration", "Regen"),
			Make(ItemId::BattleSuit, ItemCategory::Powerup, Powerup::BattleSuit, 0, 120000.0, "Battle Suit", "BS"),
			Make(ItemId::Invisibility, ItemCategory::Powerup, Powerup::Invisibility, 0, 120000.0, "Invisibility", "Invis"),
			Make(ItemId::Flight, ItemCategory::Powerup, Powerup::Flight, 0, 120000.0, "Flight", "Flight"),
			Make(ItemId::Teleporter, ItemCategory::Holdable, Holdable::Teleporter, 0, 60000.0, "Personal Teleporter", "Tele"),
			Make(ItemId::Medkit, ItemCategory::Holdable, Holdable::Medkit, 0, 60000.0, "Medkit", "Medkit"),
		};
		static_assert(sizeof(Table) / sizeof(Table[0]) == static_cast<size_t>(ItemId::Count), "item table");
		const size_t Index = static_cast<size_t>(Id);
		return Table[Index < static_cast<size_t>(ItemId::Count) ? Index : 0];
	}

	ItemId WeaponItem(int WeaponIndex)
	{
		for (int I = 1; I < static_cast<int>(ItemId::Count); ++I)
		{
			const ItemDef& Def = GetItemDef(static_cast<ItemId>(I));
			if (Def.Category == ItemCategory::Weapon && Def.Param == WeaponIndex)
			{
				return Def.Id;
			}
		}
		return ItemId::None;
	}

	bool CanPickup(const ItemDef& Item, const ItemTarget& Target)
	{
		const int OverhealCap = 2 * Target.MaxHealth;
		switch (Item.Category)
		{
		case ItemCategory::Weapon:
			return true; // a weapon can always be taken (at least 1 ammo)
		case ItemCategory::Ammo:
		{
			const int16_t Ammo = Target.Ammo[Item.Param];
			return Ammo >= 0 && Ammo < MaxAmmo;
		}
		case ItemCategory::Health:
			// +5 and mega go up to the overheal cap, +25 and +50 only up to the maximum
			return (Item.Param == 5 || Item.Param == 100) ? Target.Health < OverhealCap : Target.Health < Target.MaxHealth;
		case ItemCategory::Armor:
			return Target.Armor < OverhealCap;
		case ItemCategory::Powerup:
			return true;
		case ItemCategory::Holdable:
			return Target.HoldableItem == Holdable::None;
		default:
			return false;
		}
	}

	void ApplyPickup(const ItemDef& Item, ItemTarget& Target, int DroppedAmmo)
	{
		const int OverhealCap = 2 * Target.MaxHealth;
		switch (Item.Category)
		{
		case ItemCategory::Weapon:
		{
			Target.OwnedWeapons |= WeaponBit(Item.Param);
			int16_t& Ammo = Target.Ammo[Item.Param];
			if (Ammo < 0)
			{
				break; // infinite stays infinite
			}
			int New = Ammo;
			if (DroppedAmmo >= 0)
			{
				New += DroppedAmmo; // a dropped weapon gives the ammo stored in it
			}
			else
			{
				New = Ammo < Item.Quantity ? Item.Quantity : Ammo + 1; // Quake III: at least 1 shot more
			}
			Ammo = static_cast<int16_t>(std::min(New, MaxAmmo));
			break;
		}
		case ItemCategory::Ammo:
		{
			int16_t& Ammo = Target.Ammo[Item.Param];
			if (Ammo >= 0)
			{
				Ammo = static_cast<int16_t>(std::min(Ammo + Item.Quantity, MaxAmmo));
			}
			break;
		}
		case ItemCategory::Health:
		{
			const int Cap = (Item.Param == 5 || Item.Param == 100) ? OverhealCap : Target.MaxHealth;
			Target.Health = std::max(Target.Health, std::min(Target.Health + Item.Param, Cap));
			break;
		}
		case ItemCategory::Armor:
			Target.Armor = std::max(Target.Armor, std::min(Target.Armor + Item.Param, OverhealCap));
			break;
		case ItemCategory::Powerup:
			Target.Powerups |= static_cast<uint32_t>(Item.Param);
			break;
		case ItemCategory::Holdable:
			Target.HoldableItem = static_cast<uint8_t>(Item.Param);
			break;
		default:
			break;
		}
	}

	double ItemRespawnMs(const ItemDef& Item, bool bTeamMode, double WeaponRespawnMs)
	{
		if (Item.Category == ItemCategory::Weapon)
		{
			return bTeamMode ? WeaponTeamRespawnMs : WeaponRespawnMs;
		}
		return Item.RespawnMs;
	}

	int RegenerationTick(int Health, int MaxHealth)
	{
		if (Health < MaxHealth)
		{
			return std::min(Health + 15, MaxHealth + MaxHealth / 10);
		}
		if (Health < 2 * MaxHealth)
		{
			return std::min(Health + 5, 2 * MaxHealth);
		}
		return Health;
	}

	bool PlayerTouchesItem(const Vec3& PlayerMin, const Vec3& PlayerMax, const Vec3& ItemOrigin)
	{
		return PlayerMin.X <= ItemOrigin.X + ItemHalfSize && PlayerMax.X >= ItemOrigin.X - ItemHalfSize
			&& PlayerMin.Y <= ItemOrigin.Y + ItemHalfSize && PlayerMax.Y >= ItemOrigin.Y - ItemHalfSize
			&& PlayerMin.Z <= ItemOrigin.Z + ItemHalfSize && PlayerMax.Z >= ItemOrigin.Z - ItemHalfSize;
	}
}
