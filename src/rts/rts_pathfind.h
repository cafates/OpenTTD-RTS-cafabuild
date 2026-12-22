/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rts_pathfind.h Walking costs of tiles and the path finder of the RTS units. */

#ifndef RTS_PATHFIND_H
#define RTS_PATHFIND_H

#include "../tile_type.h"
#include "rts_type.h"

/** Walking cost of a normal grass tile. Costs are relative to this. */
static constexpr uint RTS_COST_NORMAL = 4;

/** Infantry going further than this (in tiles) marches slower until it comes closer, see RtsMarchSpeed(). */
static constexpr uint RTS_MARCH_DISTANCE = 20;
/** How many times slower. */
static constexpr uint RTS_MARCH_SLOWDOWN = 2;

bool RtsIsBridgeDeck(TileIndex tile);
bool RtsIsStepAllowed(TileIndex from, TileIndex to);
int RtsGroundPixelZ(int wx, int wy);
uint RtsTileMoveCost(TileIndex tile, RtsUnitType type = RtsUnitType::Infantry);
int RtsWalkSpeed(TileIndex tile, RtsUnitType type = RtsUnitType::Infantry);
int RtsMarchSpeed(TileIndex tile, TileIndex dest);
TileIndex RtsNearestWalkableTile(TileIndex tile, uint radius);
std::vector<TileIndex> RtsFindPath(TileIndex from, TileIndex to, RtsUnitType type = RtsUnitType::Infantry);
void RtsSmoothPath(int32_t from_x, int32_t from_y, std::vector<TileIndex> &path, RtsUnitType type = RtsUnitType::Infantry);

/**
 * Can units walk on this tile?
 * @param tile The tile.
 * @return \c true if walkable.
 */
inline bool RtsIsTileWalkable(TileIndex tile)
{
	return RtsTileMoveCost(tile) != 0;
}

#endif /* RTS_PATHFIND_H */
