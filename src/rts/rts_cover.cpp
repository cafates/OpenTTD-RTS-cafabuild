/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_cover.cpp Cover of the RTS units: buildings, trees and trenches, and the line of fire.
 *
 * Model of cover:
 *  - a soldier in a pillbox (see rts_building.cpp) has the best cover, from every side;
 *  - a soldier in a trench (close to its line) is covered from every side; so is a soldier among trees, but less;
 *  - a soldier standing close to the edge of his tile "hugs" the neighbouring tile. When that
 *    tile is a building or trees and the shooter is on that side, it covers him;
 *  - a bullet that would hit a covered soldier hits the cover instead, with a chance that
 *    depends on the kind of cover (pillbox and trench best, building, trees worst);
 *  - a soldier can lean out past the corner of a building he hugs: a line of fire may cut
 *    through the corner of a hugged building, but not through the whole building. So a
 *    soldier near the corner of a house shoots and is shot at, covered by the house, and
 *    a soldier right behind the middle of a house is hidden, and does not shoot either.
 *  - the cover of a soldier never spoils his own shots.
 *
 * Everything here runs in the game loop on every client: only integer maths.
 */

#include "../stdafx.h"
#include "../direction_func.h"
#include "../map_func.h"
#include "../object_map.h"
#include "../rail_map.h"
#include "../road_map.h"
#include "../station_map.h"
#include "../tile_map.h"
#include "../viewport_func.h"
#include "rts_building.h"
#include "rts_cover.h"
#include "rts_unit.h"
#include "rts_vehicle.h"

#include "../safeguards.h"

/** A soldier this close to the border of his tile hugs the neighbouring tile (RTS units, 6 world pixels). */
static constexpr int RTS_HUG_DISTANCE = 96;
/** A line of fire may cut through the corner of a hugged building for at most this long (RTS units, 6 world pixels). */
static constexpr int RTS_PEEK_DEPTH = 96;
/** Step when checking whether a soldier can see another, in RTS units (4 world pixels). */
static constexpr int RTS_SIGHT_STEP = 64;
/** A soldier this close to the line of a finished trench is in it (RTS units, 3 world pixels). */
static constexpr int RTS_TRENCH_HALF_WIDTH = 48;

/** Chance (in percent) that a bullet that would hit a soldier hits his cover instead, by #RtsCover. */
static constexpr uint _rts_cover_miss_chance[] = {
	0, // None
	20, // Trees
	40, // Building
	60, // Trench
	85, // Bunker
};
static_assert(std::size(_rts_cover_miss_chance) == to_underlying(RtsCover::End));

std::map<TileIndex, RtsTrench> _rts_trenches;

/**
 * What a tile does to a bullet.
 * @param tile The tile.
 * @return The kind of cover.
 */
RtsTileCover RtsGetTileCover(TileIndex tile)
{
	switch (GetTileType(tile)) {
		case TileType::House: return RtsTileCover::House;
		case TileType::Trees: return RtsTileCover::Trees;
		case TileType::Industry:
		case TileType::Void: return RtsTileCover::Solid;
		case TileType::Railway: return IsRailDepotTile(tile) ? RtsTileCover::Solid : RtsTileCover::Open;
		case TileType::Road: return IsRoadDepotTile(tile) ? RtsTileCover::Solid : RtsTileCover::Open;
		case TileType::Object: return IsObjectType(tile, OBJECT_OWNED_LAND) ? RtsTileCover::Open : RtsTileCover::Solid;
		case TileType::Station:
			if (IsRailStationTile(tile) || IsRailWaypointTile(tile) || IsDriveThroughStopTile(tile) || IsAirport(tile) || IsBuoy(tile)) return RtsTileCover::Open;
			return RtsTileCover::Solid;
		default: return RtsTileCover::Open;
	}
}

/**
 * Does a point hug a tile, i.e. is the tile a neighbour of the point's tile and the point close to the border between them?
 * @param x X of the point in RTS units.
 * @param y Y of the point in RTS units.
 * @param tile The tile.
 * @return \c true if the point hugs the tile.
 */
static bool RtsIsHugged(int32_t x, int32_t y, TileIndex tile)
{
	if (x < 0 || y < 0) return false;
	const int dx = static_cast<int>(TileX(tile)) - x / RTS_TILE_UNITS;
	const int dy = static_cast<int>(TileY(tile)) - y / RTS_TILE_UNITS;
	if (dx < -1 || dx > 1 || dy < -1 || dy > 1 || (dx == 0 && dy == 0)) return false;
	const int ox = x % RTS_TILE_UNITS;
	const int oy = y % RTS_TILE_UNITS;
	if (dx < 0 && ox >= RTS_HUG_DISTANCE) return false;
	if (dx > 0 && ox < RTS_TILE_UNITS - RTS_HUG_DISTANCE) return false;
	if (dy < 0 && oy >= RTS_HUG_DISTANCE) return false;
	if (dy > 0 && oy < RTS_TILE_UNITS - RTS_HUG_DISTANCE) return false;
	return true;
}

/**
 * Length of the part of a line that lies inside a tile.
 * @param x1 X of the start in RTS units.
 * @param y1 Y of the start in RTS units.
 * @param x2 X of the end in RTS units.
 * @param y2 Y of the end in RTS units.
 * @param tile The tile.
 * @return The length in RTS units.
 */
static int64_t RtsLengthInTile(int32_t x1, int32_t y1, int32_t x2, int32_t y2, TileIndex tile)
{
	/* Clip the line to the box of the tile; t runs from 0 to T along the line. */
	constexpr int64_t T = 1 << 16;
	const int64_t dx = static_cast<int64_t>(x2) - x1;
	const int64_t dy = static_cast<int64_t>(y2) - y1;
	int64_t t0 = 0;
	int64_t t1 = T;
	auto clip = [&](int64_t p, int64_t d, int64_t lo, int64_t hi) {
		if (d == 0) {
			if (p < lo || p > hi) t1 = -1;
			return;
		}
		int64_t ta = (lo - p) * T / d;
		int64_t tb = (hi - p) * T / d;
		if (ta > tb) std::swap(ta, tb);
		t0 = std::max(t0, ta);
		t1 = std::min(t1, tb);
	};
	const int64_t bx = static_cast<int64_t>(TileX(tile)) * RTS_TILE_UNITS;
	const int64_t by = static_cast<int64_t>(TileY(tile)) * RTS_TILE_UNITS;
	clip(x1, dx, bx, bx + RTS_TILE_UNITS);
	clip(y1, dy, by, by + RTS_TILE_UNITS);
	if (t1 <= t0) return 0;

	const int64_t len = static_cast<int64_t>(RtsIntSqrt(static_cast<uint64_t>(dx * dx + dy * dy)));
	return (t1 - t0) * len / T;
}

/**
 * May a line pass through a building or trees that a soldier at one of its ends hugs?
 * It may when it only cuts the corner: the soldier leans out past it.
 * @param x X of the soldier in RTS units.
 * @param y Y of the soldier in RTS units.
 * @param tile The tile with the building or trees.
 * @param x1 X of the start of the line in RTS units.
 * @param y1 Y of the start of the line in RTS units.
 * @param x2 X of the end of the line in RTS units.
 * @param y2 Y of the end of the line in RTS units.
 * @return \c true if the tile does not stop the line.
 */
bool RtsMayPassHuggedTile(int32_t x, int32_t y, TileIndex tile, int32_t x1, int32_t y1, int32_t x2, int32_t y2)
{
	return RtsIsHugged(x, y, tile) && RtsLengthInTile(x1, y1, x2, y2, tile) <= RTS_PEEK_DEPTH;
}

/**
 * Can a soldier at one point see and shoot at another point? Houses and other buildings block the view, trees do not.
 * A soldier may lean out past the corner of a building he hugs.
 * @param x1 X of the shooter in RTS units.
 * @param y1 Y of the shooter in RTS units.
 * @param x2 X of the target in RTS units.
 * @param y2 Y of the target in RTS units.
 * @return \c true if nothing blocks the line.
 */
bool RtsHasLineOfFire(int32_t x1, int32_t y1, int32_t x2, int32_t y2)
{
	const int64_t dx = x2 - x1;
	const int64_t dy = y2 - y1;
	const int64_t len = static_cast<int64_t>(RtsIntSqrt(static_cast<uint64_t>(dx * dx + dy * dy)));
	TileIndex last = RtsTileAt(x1, y1);
	const TileIndex end = RtsTileAt(x2, y2);
	for (int64_t d = RTS_SIGHT_STEP; d < len; d += RTS_SIGHT_STEP) {
		TileIndex tile = RtsTileAt(x1 + static_cast<int32_t>(dx * d / len), y1 + static_cast<int32_t>(dy * d / len));
		if (tile == last) continue;
		if (tile == end) break;
		last = tile;
		RtsTileCover cover = RtsGetTileCover(tile);
		if (cover != RtsTileCover::House && cover != RtsTileCover::Solid) continue;
		if (RtsMayPassHuggedTile(x1, y1, tile, x1, y1, x2, y2) || RtsMayPassHuggedTile(x2, y2, tile, x1, y1, x2, y2)) continue;
		return false;
	}
	return true;
}

/**
 * Find the cover of a soldier against a shooter.
 * @param x X of the soldier in RTS units.
 * @param y Y of the soldier in RTS units.
 * @param sx X of the shooter in RTS units.
 * @param sy Y of the shooter in RTS units.
 * @return The best cover the soldier has against the shooter.
 */
RtsCoverInfo RtsGetCover(int32_t x, int32_t y, int32_t sx, int32_t sy)
{
	const TileIndex own = RtsTileAt(x, y);
	if (RtsIsBunkerTile(own)) return { RtsCover::Bunker, own };
	if (RtsIsInTrench(x, y)) return { RtsCover::Trench, own };

	/* Behind a burnt out vehicle: as good as a house. */
	if (!_rts_wrecks.empty() && RtsIsBehindWreck(x, y, sx, sy)) return { RtsCover::Building, INVALID_TILE };

	RtsCoverInfo best;
	if (IsTileType(own, TileType::Trees)) best = { RtsCover::Trees, own };
	if (x < 0 || y < 0) return best;

	const int64_t dx = static_cast<int64_t>(sx) - x;
	const int64_t dy = static_cast<int64_t>(sy) - y;
	const int64_t len = static_cast<int64_t>(RtsIntSqrt(static_cast<uint64_t>(dx * dx + dy * dy)));
	if (len == 0) return best;

	/* Neighbouring tiles that the soldier hugs. */
	const int ox = x % RTS_TILE_UNITS;
	const int oy = y % RTS_TILE_UNITS;
	const int nx = ox < RTS_HUG_DISTANCE ? -1 : (ox >= RTS_TILE_UNITS - RTS_HUG_DISTANCE ? 1 : 0);
	const int ny = oy < RTS_HUG_DISTANCE ? -1 : (oy >= RTS_TILE_UNITS - RTS_HUG_DISTANCE ? 1 : 0);

	auto consider = [&](int ddx, int ddy) {
		const int tx = static_cast<int>(TileX(own)) + ddx;
		const int ty = static_cast<int>(TileY(own)) + ddy;
		if (tx < 0 || ty < 0 || tx > static_cast<int>(Map::MaxX()) || ty > static_cast<int>(Map::MaxY())) return;
		const TileIndex tile = TileXY(tx, ty);

		RtsCover cover;
		switch (RtsGetTileCover(tile)) {
			case RtsTileCover::House:
			case RtsTileCover::Solid: cover = RtsCover::Building; break;
			case RtsTileCover::Trees: cover = RtsCover::Trees; break;
			default: return;
		}
		if (cover <= best.cover) return;

		/* The shooter must be on the side of the cover: within 60 degrees of a side, or 30 degrees of a corner. */
		const int64_t dot = dx * ddx + dy * ddy;
		if (ddx != 0 && ddy != 0) {
			if (dot * 1000 < len * 1225) return; // cos(30) * sqrt(2) ~ 1.225
		} else {
			if (dot * 2 < len) return; // cos(60) = 0.5
		}
		best = { cover, tile };
	};
	if (nx != 0) consider(nx, 0);
	if (ny != 0) consider(0, ny);
	if (nx != 0 && ny != 0) consider(nx, ny);
	return best;
}

/**
 * Chance that a bullet that would hit a soldier hits his cover instead.
 * @param cover The kind of cover.
 * @return The chance in percent.
 */
uint RtsCoverMissChance(RtsCover cover)
{
	if (cover >= RtsCover::End) return 0;
	return _rts_cover_miss_chance[to_underlying(cover)];
}

/* ---------------------------------------------------------------------------------------------- */
/* Trenches                                                                                         */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Is there a finished trench on a tile?
 * @param tile The tile.
 * @return \c true if soldiers on the tile are in a trench.
 */
bool RtsIsTrench(TileIndex tile)
{
	auto it = _rts_trenches.find(tile);
	return it != _rts_trenches.end() && it->second.work >= RTS_TRENCH_WORK;
}

/**
 * Is a point in a finished trench: on its tile, and close to the trench line?
 * @param x X of the point in RTS units.
 * @param y Y of the point in RTS units.
 * @return \c true if a soldier at the point is in the trench.
 */
bool RtsIsInTrench(int32_t x, int32_t y)
{
	if (_rts_trenches.empty()) return false;
	const TileIndex tile = RtsTileAt(x, y);
	auto it = _rts_trenches.find(tile);
	if (it == _rts_trenches.end() || it->second.work < RTS_TRENCH_WORK) return false;

	/* Distance from the line through the middle of the tile, across the direction its diggers looked. */
	const TileIndexDiffC d = TileIndexDiffCByDir(ChangeDir(it->second.facing, DirDiff::Right90));
	const int64_t px = static_cast<int64_t>(x) - (TileX(tile) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2);
	const int64_t py = static_cast<int64_t>(y) - (TileY(tile) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2);
	const int64_t cross = px * d.y - py * d.x;
	return cross * cross <= static_cast<int64_t>(RTS_TRENCH_HALF_WIDTH) * RTS_TRENCH_HALF_WIDTH * (d.x * d.x + d.y * d.y);
}

/**
 * Can soldiers dig (or go on digging) a trench on a tile? On open ground and among trees.
 * @param tile The tile.
 * @return \c true if a trench can be dug there.
 */
bool RtsCanDigTrench(TileIndex tile)
{
	if (tile >= Map::Size()) return false;
	if (!IsTileType(tile, TileType::Clear) && !IsTileType(tile, TileType::Trees)) return false;
	return !RtsIsTrench(tile);
}

/**
 * Redraw a trench and the tiles around it.
 * @param tile The tile of the trench.
 */
static void RtsMarkTrenchDirty(TileIndex tile)
{
	MarkTileDirtyByTile(tile);
}

/**
 * How many of the pits of a trench are drawn: they appear one by one while the trench is dug.
 * @param trench The trench.
 * @return The number of pits.
 */
uint RtsTrenchPitsShown(const RtsTrench &trench)
{
	return std::min<uint>(RTS_TRENCH_PITS, (trench.work * RTS_TRENCH_PITS + RTS_TRENCH_WORK - 1) / RTS_TRENCH_WORK);
}

/**
 * Soldiers dig a trench.
 * @param tile The tile of the trench.
 * @param work Soldier ticks of work.
 * @param facing Where the digging squad looks; used when the trench is started.
 * @return \c true if the trench was finished by this work.
 */
bool RtsAddTrenchWork(TileIndex tile, uint work, Direction facing)
{
	if (!RtsCanDigTrench(tile)) return false;

	RtsTrench &t = _rts_trenches[tile];
	if (t.tile != tile) t = { tile, 0, facing };

	const uint pits = RtsTrenchPitsShown(t);
	t.work = static_cast<uint16_t>(std::min<uint>(RTS_TRENCH_WORK, t.work + work));
	if (RtsTrenchPitsShown(t) != pits) RtsMarkTrenchDirty(tile);
	return t.work >= RTS_TRENCH_WORK;
}

/**
 * A point on the line of a trench. The trench runs through the middle of the tile, across the direction its diggers looked.
 * @param tile The tile of the trench.
 * @param facing Where the diggers looked.
 * @param index Which point, from 0 to count - 1.
 * @param count Number of evenly spread points.
 * @return The point in RTS units.
 */
Point RtsTrenchPoint(TileIndex tile, Direction facing, uint index, uint count)
{
	const Direction along = ChangeDir(facing, DirDiff::Right90);
	const TileIndexDiffC d = TileIndexDiffCByDir(along);
	/* Offset along X and/or Y from the middle of the tile; on a diagonal line both change, so the points stay inside the tile. */
	const int pos = (RTS_TILE_UNITS / 2) * (2 * static_cast<int>(index) + 1 - static_cast<int>(count)) / static_cast<int>(count);
	const int32_t cx = TileX(tile) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2;
	const int32_t cy = TileY(tile) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2;
	return { cx + d.x * pos, cy + d.y * pos };
}

/**
 * A place for a soldier in a trench.
 * @param tile The tile of the trench.
 * @param index The place, from 0 to RTS_TRENCH_SPOTS - 1.
 * @return The place in RTS units.
 */
Point RtsTrenchSpot(TileIndex tile, uint index)
{
	auto it = _rts_trenches.find(tile);
	const Direction facing = it != _rts_trenches.end() ? it->second.facing : Direction::NE;
	return RtsTrenchPoint(tile, facing, index, RTS_TRENCH_SPOTS);
}

/**
 * Forget trenches on tiles where something else was built. Called once a day.
 */
void RtsTrenchDailyLoop()
{
	std::erase_if(_rts_trenches, [](const auto &it) {
		TileIndex tile = it.first;
		if (tile < Map::Size() && (IsTileType(tile, TileType::Clear) || IsTileType(tile, TileType::Trees))) return false;
		if (tile < Map::Size()) RtsMarkTrenchDirty(tile);
		return true;
	});
}

/**
 * Mix the trenches into the network checksum.
 * @param hash The checksum so far (FNV-1a).
 * @return The new checksum.
 */
uint32_t RtsTrenchChecksum(uint32_t hash)
{
	for (const auto &[tile, t] : _rts_trenches) {
		for (uint32_t v : { tile.base(), static_cast<uint32_t>(t.work), static_cast<uint32_t>(t.facing) }) {
			for (int i = 0; i < 4; i++) {
				hash ^= (v >> (i * 8)) & 0xFF;
				hash *= 16777619U;
			}
		}
	}
	return hash;
}
