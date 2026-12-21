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
};

const RtsWeaponInfo &RtsGetWeaponInfo(RtsWeapon weapon);
std::optional<RtsWeapon> RtsParseWeapon(std::string_view name);

void RtsSoldierCombatTick(Squad *sq, Soldier *s);
void RtsRemoveDeadSoldiers();
bool RtsSoldierHasEnemyTarget(const Squad *sq, const Soldier *s);
void RtsSquadFollowFireOrder(Squad *sq);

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
