/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rts_combat.h Weapons, shooting and damage of the RTS units. */

#ifndef RTS_COMBAT_H
#define RTS_COMBAT_H

#include "rts_type.h"
#include "../house_type.h"

/**
 * Properties of a weapon. Times are in game ticks (about 37 per second),
 * distances in RTS units (a tile is #RTS_TILE_UNITS).
 */
struct RtsWeaponInfo {
	std::string_view name; ///< Name in console commands.
	int32_t range; ///< How far soldiers shoot.
	uint8_t burst; ///< Shots in one burst.
	uint8_t burst_gap; ///< Ticks between the shots of a burst.
	uint16_t reload; ///< Ticks between bursts.
	uint16_t reload_random; ///< Up to this many ticks more between bursts, so soldiers do not shoot in step.
	uint8_t damage_min; ///< Smallest damage of a hit.
	uint8_t damage_max; ///< Largest damage of a hit.
	uint16_t spread; ///< Largest aiming error of a standing soldier: sideways miss per 1024 RTS units of distance.
	uint16_t moving_spread; ///< Largest aiming error of a walking soldier.
	uint8_t penetration; ///< How thick armour of vehicles it pierces (see RtsVehicleInfo).
	uint16_t splash_radius; ///< Explosive weapons: how far the explosion hurts people, in RTS units; 0 for bullets.
	uint8_t splash_damage; ///< Explosive weapons: damage in the middle of the explosion.
	RtsSound sound; ///< Sound of a shot.

	/** @return Does it shoot explosives instead of bullets? */
	constexpr bool IsExplosive() const { return this->splash_radius != 0; }
};

const RtsWeaponInfo &RtsGetWeaponInfo(RtsWeapon weapon);
std::optional<RtsWeapon> RtsParseWeapon(std::string_view name);

void RtsSoldierCombatTick(Squad *sq, Soldier *s);
void RtsVehicleCombatTick(Squad *sq, Soldier *v);
void RtsRemoveDeadSoldiers();
bool RtsCanHurtUnit(const Squad *sq, RtsUnitType type);
int RtsTargetReluctance(const Squad *sq, RtsUnitType type);
bool RtsSoldierHasEnemyTarget(const Squad *sq, const Soldier *s);
void RtsSquadFollowFireOrder(Squad *sq);
void RtsExplode(int32_t x, int32_t y, int radius, uint damage, Owner shooter, CivilianID aim_civ, const Soldier *spare);
void RtsDestroyVehicle(Vehicle *v);

/** Damage taken by a house from stray bullets. Part of the game state. */
struct RtsHouseDamage {
	TileIndex tile = INVALID_TILE; ///< The northern tile of the house.
	HouseID house{}; ///< Type of the house, so a new house on the same spot starts undamaged.
	uint16_t damage = 0; ///< Damage taken so far.
};

/** Damage of houses, by their northern tile. Ordered, so it is always iterated in the same order. */
extern std::map<TileIndex, RtsHouseDamage> _rts_house_damage;

void RtsCombatDailyLoop();
uint32_t RtsCombatChecksum(uint32_t hash);

#endif /* RTS_COMBAT_H */
