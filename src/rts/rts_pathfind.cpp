/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_pathfind.cpp Walking costs of tiles and the path finder of the RTS units.
 *
 * The path finder is a plain A* over tiles with 8 neighbours. It runs inside the
 * game loop, so it must give the same result on every client:
 *  - integer costs only;
 *  - the open list is ordered by (f, h, tile), so ties are broken the same way everywhere;
 *  - the hash map is only used for lookups, never iterated.
 */

#include "../stdafx.h"
#include "../map_func.h"
#include "../tile_map.h"
#include "../slope_func.h"
#include "../clear_map.h"
#include "../rail_map.h"
#include "../road_map.h"
#include "../station_map.h"
#include "../object_map.h"
#include "rts_pathfind.h"

#include <queue>
#include <unordered_map>

#include "../safeguards.h"

/** Maximum number of tiles the path finder looks at for one path. */
static constexpr uint RTS_PATHFIND_MAX_NODES = 10000;

/**
 * Walking cost of a tile.
 * @param tile The tile.
 * @return Cost relative to #RTS_COST_NORMAL, or 0 if units cannot walk there.
 */
uint RtsTileMoveCost(TileIndex tile)
{
	if (tile >= Map::Size() || !IsValidTile(tile)) return 0;

	uint cost;
	switch (GetTileType(tile)) {
		case TileType::Clear:
			cost = (IsClearGround(tile, ClearGround::Grass) || IsClearGround(tile, ClearGround::Desert)) ? RTS_COST_NORMAL : RTS_COST_NORMAL + 1;
			break;

		case TileType::Trees:
			cost = RTS_COST_NORMAL + 2;
			break;

		case TileType::Railway:
			if (IsRailDepotTile(tile)) return 0;
			cost = RTS_COST_NORMAL;
			break;

		case TileType::Road:
			if (IsRoadDepotTile(tile)) return 0;
			cost = RTS_COST_NORMAL - 1;
			break;

		case TileType::Station:
			/* Platforms and drive-through stops are open; station buildings, docks, airports are not. */
			if (!IsRailStationTile(tile) && !IsRailWaypointTile(tile) && !IsDriveThroughStopTile(tile)) return 0;
			cost = RTS_COST_NORMAL - 1;
			break;

		case TileType::TunnelBridge:
			cost = RTS_COST_NORMAL - 1;
			break;

		case TileType::Object:
			if (!IsObjectType(tile, OBJECT_OWNED_LAND)) return 0;
			cost = RTS_COST_NORMAL;
			break;

		default:
			/* Houses, industries, water and the map border. */
			return 0;
	}

	Slope slope = GetTileSlope(tile);
	if (IsSteepSlope(slope)) {
		cost += 4;
	} else if (slope != SLOPE_FLAT) {
		cost += 1;
	}
	return cost;
}

/**
 * Walking speed on a tile.
 * @param tile The tile.
 * @return Speed in RTS units per tick.
 */
int RtsWalkSpeed(TileIndex tile)
{
	/* 6 units per tick on grass: a tile in about one second. */
	uint cost = RtsTileMoveCost(tile);
	if (cost == 0) cost = RTS_COST_NORMAL;
	return std::max<int>(2, 24 / cost);
}

/**
 * Find the walkable tile nearest to the given one.
 * @param tile Tile to start from.
 * @param radius How far to look, in tiles.
 * @return The tile itself if walkable, else the nearest walkable tile, or INVALID_TILE.
 */
TileIndex RtsNearestWalkableTile(TileIndex tile, uint radius)
{
	if (RtsIsTileWalkable(tile)) return tile;

	int tx = TileX(tile);
	int ty = TileY(tile);
	/* Look in growing squares, always in the same order. */
	for (int r = 1; r <= static_cast<int>(radius); r++) {
		for (int dy = -r; dy <= r; dy++) {
			for (int dx = -r; dx <= r; dx++) {
				if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
				int x = tx + dx;
				int y = ty + dy;
				if (x < 0 || y < 0 || x >= static_cast<int>(Map::SizeX()) || y >= static_cast<int>(Map::SizeY())) continue;
				TileIndex t = TileXY(x, y);
				if (RtsIsTileWalkable(t)) return t;
			}
		}
	}
	return INVALID_TILE;
}

/** Entry in the open list of the path finder. */
struct RtsOpenNode {
	uint32_t f; ///< Estimated total cost.
	uint32_t h; ///< Estimated remaining cost.
	uint32_t tile; ///< The tile.

	/** Order for the priority queue: the "largest" element is popped first, so invert. */
	bool operator<(const RtsOpenNode &other) const
	{
		if (this->f != other.f) return this->f > other.f;
		if (this->h != other.h) return this->h > other.h;
		return this->tile > other.tile;
	}
};

/** What the path finder knows about a visited tile. */
struct RtsNodeInfo {
	uint32_t g; ///< Cost from the start.
	uint32_t parent; ///< Tile we came from.
	bool closed; ///< Has the tile been expanded?
};

/**
 * Lower bound of the cost to walk between two tiles (octile distance with the cheapest tile cost).
 * @param a First tile.
 * @param b Second tile.
 * @return Cost estimate.
 */
static uint32_t RtsHeuristic(TileIndex a, TileIndex b)
{
	uint dx = Delta(TileX(a), TileX(b));
	uint dy = Delta(TileY(a), TileY(b));
	uint diag = std::min(dx, dy);
	uint straight = std::max(dx, dy) - diag;
	return (RTS_COST_NORMAL - 1) * (10 * straight + 14 * diag);
}

/**
 * Find a walking path between two tiles.
 * When the destination cannot be reached, the path leads to the reachable tile closest to it.
 * @param from Start tile (does not need to be walkable).
 * @param to Destination tile.
 * @return Tiles to walk through, not including \a from. Empty if there is nowhere to go.
 */
std::vector<TileIndex> RtsFindPath(TileIndex from, TileIndex to)
{
	std::vector<TileIndex> path;
	if (from == to) return path;

	/* Neighbours in a fixed order: the four straight ones first, then the diagonals. */
	static const int8_t dxs[8] = { 1, 0, -1, 0, 1, -1, -1, 1 };
	static const int8_t dys[8] = { 0, 1, 0, -1, 1, 1, -1, -1 };

	std::unordered_map<uint32_t, RtsNodeInfo> nodes;
	std::priority_queue<RtsOpenNode> open;

	nodes[from.base()] = { 0, from.base(), false };
	open.push({ RtsHeuristic(from, to), RtsHeuristic(from, to), from.base() });

	uint32_t best_tile = from.base();
	uint32_t best_h = RtsHeuristic(from, to);
	uint32_t best_g = 0;
	uint expanded = 0;
	bool found = false;

	while (!open.empty() && expanded < RTS_PATHFIND_MAX_NODES) {
		RtsOpenNode cur = open.top();
		open.pop();

		RtsNodeInfo &info = nodes[cur.tile];
		if (info.closed) continue;
		if (cur.f != info.g + cur.h) continue; // Outdated entry, a cheaper one was pushed later.
		info.closed = true;
		expanded++;

		/* Remember the closest tile, in case the destination is unreachable. */
		if (cur.h < best_h || (cur.h == best_h && (info.g < best_g || (info.g == best_g && cur.tile < best_tile)))) {
			best_tile = cur.tile;
			best_h = cur.h;
			best_g = info.g;
		}

		if (cur.tile == to.base()) {
			found = true;
			break;
		}

		uint32_t g = info.g;
		int x = TileX(TileIndex{cur.tile});
		int y = TileY(TileIndex{cur.tile});

		for (int i = 0; i < 8; i++) {
			int nx = x + dxs[i];
			int ny = y + dys[i];
			if (nx < 0 || ny < 0 || nx >= static_cast<int>(Map::SizeX()) || ny >= static_cast<int>(Map::SizeY())) continue;

			TileIndex next = TileXY(nx, ny);
			uint cost = RtsTileMoveCost(next);
			if (cost == 0) continue;

			bool diagonal = (dxs[i] != 0 && dys[i] != 0);
			if (diagonal) {
				/* Do not cut corners of houses and other obstacles. */
				if (!RtsIsTileWalkable(TileXY(nx, y)) || !RtsIsTileWalkable(TileXY(x, ny))) continue;
			}

			uint32_t ng = g + cost * (diagonal ? 14 : 10);
			auto [it, inserted] = nodes.try_emplace(next.base(), RtsNodeInfo{ ng, cur.tile, false });
			if (!inserted) {
				if (it->second.closed || it->second.g <= ng) continue;
				it->second.g = ng;
				it->second.parent = cur.tile;
			}
			uint32_t h = RtsHeuristic(next, to);
			open.push({ ng + h, h, next.base() });
		}
	}

	uint32_t end = found ? to.base() : best_tile;
	for (uint32_t t = end; t != from.base(); t = nodes[t].parent) {
		path.push_back(TileIndex{t});
	}
	std::reverse(path.begin(), path.end());
	return path;
}
