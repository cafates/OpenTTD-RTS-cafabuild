/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_artillery.h Indirect fire: shells that fly high over houses, trees and people, and take a while to land.
 *
 * Any weapon with RtsWeaponInfo::min_range fires this way. Whoever has such a gun
 *  - finds something to shoot at with RtsFindArtilleryTarget(), or checks a target with RtsCanShellSquad() or RtsCanShellPoint();
 *  - calls RtsFireShell(), and waits for the reload time of the weapon.
 * The shells do the rest themselves (see RtsShellTick()).
 *
 * Guns only shoot at what a unit of their own side sees, see RtsIsPointSeen() and RtsIsSquadSeen().
 */

#ifndef RTS_ARTILLERY_H
#define RTS_ARTILLERY_H

#include "rts_type.h"
#include "../company_type.h"
#include "../tile_type.h"
#include "../core/geometry_type.hpp"

struct RtsWeaponInfo;

/** How far soldiers and vehicles see targets for the artillery, in RTS units. */
static constexpr int32_t RTS_SPOTTING_RANGE = 12 * RTS_TILE_UNITS;

/** A shell of the artillery in the air. Part of the game state. */
struct RtsShell {
	int32_t from_x = 0; ///< X of the gun in RTS units.
	int32_t from_y = 0; ///< Y of the gun in RTS units.
	int32_t x = 0; ///< X where it lands in RTS units.
	int32_t y = 0; ///< Y where it lands in RTS units.
	uint16_t left = 0; ///< Ticks until it lands.
	uint16_t flight = 1; ///< Ticks of the whole flight.
	RtsWeapon weapon = RtsWeapon::End; ///< The weapon that fired it.
	Owner owner = INVALID_OWNER; ///< Whose shell it is.
	TileIndex order = INVALID_TILE; ///< The house, building, road, track or bridge the gun was ordered to shoot at (see Squad::fire_tile), or INVALID_TILE.
};

/** The shells in the air, in the order they were fired. */
extern std::vector<RtsShell> _rts_shells;

Point RtsGetSquadMiddle(const Squad *sq);
bool RtsIsPointSeen(Owner owner, int32_t x, int32_t y);
bool RtsIsSquadSeen(Owner owner, const Squad *target);
bool RtsIsInArtilleryRange(int32_t gun_x, int32_t gun_y, int32_t x, int32_t y, const RtsWeaponInfo &wi);
bool RtsCanShellPoint(Owner owner, int32_t gun_x, int32_t gun_y, int32_t x, int32_t y, const RtsWeaponInfo &wi);
bool RtsCanShellSquad(Owner owner, int32_t gun_x, int32_t gun_y, const Squad *target, const RtsWeaponInfo &wi, bool ordered);
Squad *RtsFindArtilleryTarget(Owner owner, int32_t gun_x, int32_t gun_y, const RtsWeaponInfo &wi, SquadID current);
void RtsFireShell(Owner owner, int32_t gun_x, int32_t gun_y, int32_t x, int32_t y, RtsWeapon weapon, TileIndex order);

void RtsShellTick();
void RtsShellsChangeOwnership(Owner old_owner, Owner new_owner);
void RtsShellsAfterLoad();
uint32_t RtsShellChecksum(uint32_t hash);

#endif /* RTS_ARTILLERY_H */
