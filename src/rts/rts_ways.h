/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rts_ways.h Roads, railways and bridges that are damaged, blown up and repaired. */

#ifndef RTS_WAYS_H
#define RTS_WAYS_H

#include "rts_type.h"
#include "../command_type.h"
#include "../company_type.h"
#include "../tile_type.h"
#include "../core/geometry_type.hpp"

/**
 * Damage of a road tile, a rail tile or a whole bridge (for road or rail). The map keeps the road or track: while it is
 * broken, the path finders and the vehicles act as if it was not there, see RtsIsWayBroken(). Part of the game state.
 */
struct RtsWay {
	TileIndex tile = INVALID_TILE; ///< The tile; for a bridge the end with the lower number.
	uint16_t damage = 0; ///< Damage taken so far.
	uint16_t work = 0; ///< Engineer ticks spent on the repair.
	bool broken = false; ///< Nobody can drive there until it is repaired.
	Owner breaker = INVALID_OWNER; ///< Who hit it last.
	bool deliberate = false; ///< Was that on purpose? Then the engineers of the breaker leave it alone.
};

/** An explosive charge with a burning fuse. Part of the game state. */
struct RtsCharge {
	TileIndex tile = INVALID_TILE; ///< What it destroys, see RtsWay::tile.
	int32_t x = 0; ///< X in RTS units.
	int32_t y = 0; ///< Y in RTS units.
	uint16_t fuse = 0; ///< Ticks until the explosion.
	Owner owner = INVALID_OWNER; ///< Who placed it.
};

/** All damaged and broken ways. Ordered, so they are always iterated in the same order. */
extern std::map<TileIndex, RtsWay> _rts_ways;
/** All charges, oldest first. */
extern std::vector<RtsCharge> _rts_charges;

/** Time from planting a charge until the explosion, in ticks (about 5 seconds). */
static constexpr uint16_t RTS_CHARGE_FUSE = 200;
/** Engineers this close to the middle of their place of work can work there (RTS units). */
static constexpr int RTS_WAY_REACH = RTS_TILE_UNITS * 3 / 4;

/* For the path finders, the vehicles and the building tools. */
bool RtsIsWayBroken(TileIndex tile);
CommandCost RtsCheckWayIsIntact(TileIndex tile);

TileIndex RtsGetWayTile(TileIndex tile);
bool RtsIsBridgeWay(TileIndex way);
uint RtsGetWayHitPoints(TileIndex way);
uint RtsGetWayRepairWork(TileIndex way);
uint RtsGetDemolitionWork(TileIndex way);
Point RtsGetWayPoint(TileIndex way, int32_t from_x, int32_t from_y);
Point RtsGetWayCentre(TileIndex way);
TileIndex RtsFindWayToRepair(Owner owner, int32_t x, int32_t y, int distance);

void RtsDamageWay(TileIndex tile, uint damage, Owner shooter, bool deliberate);
void RtsAddRepairWork(TileIndex way);
void RtsPlantCharge(TileIndex way, int32_t x, int32_t y, Owner owner);

void RtsWayTick();
void RtsWayDailyLoop();
void RtsWaysChangeOwnership(Owner old_owner, Owner new_owner);
void RtsWaysAfterLoad();
void RtsClearWays();
uint32_t RtsWayChecksum(uint32_t hash);

#endif /* RTS_WAYS_H */
