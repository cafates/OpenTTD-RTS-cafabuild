/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rts_cover.h Cover of the RTS units: buildings, trees and trenches, and the line of fire. */

#ifndef RTS_COVER_H
#define RTS_COVER_H

#include "rts_type.h"
#include "../direction_type.h"

/** What a tile does to a bullet flying over it. */
enum class RtsTileCover : uint8_t {
	Open, ///< Nothing in the way.
	Trees, ///< Trees stop some bullets.
	House, ///< A town house: stops the bullet and takes damage.
	Solid, ///< Another building: stops the bullet.
};

/** Kinds of cover of a soldier, from worst to best. */
enum class RtsCover : uint8_t {
	None, ///< In the open.
	Trees, ///< Among trees, or behind them.
	Building, ///< Behind a house, another building or the wreck of a vehicle.
	Trench, ///< In a trench.
	Bunker, ///< In a pillbox.
	End, ///< End marker.
};

/** Where a soldier's cover is. */
struct RtsCoverInfo {
	RtsCover cover = RtsCover::None; ///< The kind of cover.
	TileIndex tile = INVALID_TILE; ///< The tile with the cover (the soldier's own tile for trees and trenches, INVALID_TILE for a wreck).
};

/** A trench, finished or being dug. Part of the game state. */
struct RtsTrench {
	TileIndex tile = INVALID_TILE; ///< The tile of the trench.
	uint16_t work = 0; ///< Work done so far, in soldier ticks; finished at #RTS_TRENCH_WORK.
	Direction facing = Direction::NE; ///< Where the squad that dug it looked; the trench runs across it.
};

/** Trenches by tile. Ordered, so it is always iterated in the same order. */
extern std::map<TileIndex, RtsTrench> _rts_trenches;

/**
 * Work to dig one trench tile, in soldier ticks (a tick is 27 ms).
 * A squad of 6 digs two tiles, 3 soldiers on each, in about 15 seconds.
 */
static constexpr uint16_t RTS_TRENCH_WORK = 3 * 555;
/** Places for soldiers along the trench on one tile (see RtsTrenchSpot()). */
static constexpr uint RTS_TRENCH_SPOTS = 4;
/** Pits drawn along the trench on one tile; they appear one by one while it is dug. */
static constexpr uint RTS_TRENCH_PITS = 8;

RtsTileCover RtsGetTileCover(TileIndex tile);
bool RtsHasLineOfFire(int32_t x1, int32_t y1, int32_t x2, int32_t y2);
bool RtsMayPassHuggedTile(int32_t x, int32_t y, TileIndex tile, int32_t x1, int32_t y1, int32_t x2, int32_t y2);
RtsCoverInfo RtsGetCover(int32_t x, int32_t y, int32_t sx, int32_t sy);
uint RtsCoverMissChance(RtsCover cover);

bool RtsIsTrench(TileIndex tile);
bool RtsIsInTrench(int32_t x, int32_t y);
bool RtsCanDigTrench(TileIndex tile);
bool RtsAddTrenchWork(TileIndex tile, uint work, Direction facing);
uint RtsTrenchPitsShown(const RtsTrench &trench);
Point RtsTrenchPoint(TileIndex tile, Direction facing, uint index, uint count);
Point RtsTrenchSpot(TileIndex tile, uint index);
void RtsTrenchDailyLoop();
uint32_t RtsTrenchChecksum(uint32_t hash);

#endif /* RTS_COVER_H */
