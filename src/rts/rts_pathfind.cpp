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
#include "../bridge_map.h"
#include "../landscape.h"
#include "../rail_map.h"
#include "../road_map.h"
#include "../station_map.h"
#include "../tunnelbridge_map.h"
#include "../object_map.h"
#include "rts_type.h"
#include "rts_pathfind.h"
#include "rts_ways.h"

#include <queue>

#include "../safeguards.h"

/** From this distance on (in tiles) a path counts as long: see RtsHeuristicPercent(). */
static constexpr uint RTS_PATHFIND_FAR = 64;
/** Maximum number of tiles the path finder looks at for a short path. Enough for a detour to a bridge. */
static constexpr uint RTS_PATHFIND_MAX_NODES = 40000;
/** Same for a long path. Enough to cross a 1024x1024 map with rivers. */
static constexpr uint RTS_PATHFIND_MAX_NODES_FAR = 150000;
/** Longest straight piece made by RtsSmoothPath(), in path tiles. Limits the work of smoothing a long path. */
static constexpr uint RTS_SMOOTH_MAX_SKIP = 16;
/** Distance between the points tested along a straight line, in RTS units (2 world pixels). */
static constexpr int RTS_LINE_STEP = 32;
/** Half width of the corridor that must be free along a straight line, in RTS units (3 world pixels). */
static constexpr int RTS_LINE_MARGIN = 48;

/** Extra cost of railway tiles for vehicles, see RtsTilePathCost(). */
static constexpr uint RTS_TRACK_COST = 5;

/** How a kind of unit moves. The costs must not be lower than RTS_COST_NORMAL - 1, see RtsHeuristic(). */
struct RtsMoveInfo {
	uint8_t speed; ///< Speed in RTS units per tick, multiplied by the cost of the tile.
	uint8_t road; ///< Cost of roads and platforms.
	uint8_t open; ///< Cost of grass.
	uint8_t trees; ///< Cost of tiles with trees.
	uint8_t slope; ///< Extra cost of a slope; four times that for a steep one.
};

/** How the units move, in the order of #RtsUnitType. */
static const RtsMoveInfo _rts_move_info[] = {
	{ 24, RTS_COST_NORMAL - 1, RTS_COST_NORMAL,  RTS_COST_NORMAL + 2, 1 }, // Infantry and civilians: 8 on roads, 6 on grass. Soldiers are slower, see RtsInfantrySpeed().
	{ 32, 3,                   4,                6,                   1 }, // Tank: 10 on roads, 8 on grass.
	{ 57, 3,                   7,                16,                  2 }, // Armoured car: 19 on roads, 8 on grass.
	{ 45, 3,                   5,                10,                  1 }, // Armoured personnel carrier: 15 on roads, 9 on grass.
	{ 10, 3,                   5,                8,                   2 }, // Towed gun, pushed by its crew: 3 on roads, 2 elsewhere, slower than soldiers.
	{ 30, 3,                   4,                7,                   1 }, // Self-propelled gun: 10 on roads, 7 on grass.
};
static_assert(std::size(_rts_move_info) == to_underlying(RtsUnitType::Train)); // The trains have their own path finder.

/**
 * Is this the middle of a road or railway bridge over water? Units walk on the deck there.
 * Under bridges over land they walk on the ground.
 * @param tile The tile.
 * @return \c true if units on this tile are on a bridge. Never on a broken one.
 */
bool RtsIsBridgeDeck(TileIndex tile)
{
	if (!IsTileType(tile, TileType::Water) || !IsBridgeAbove(tile)) return false;
	const TileIndex end = GetSouthernBridgeEnd(tile);
	return GetTunnelBridgeTransportType(end) != TransportType::Water && !RtsIsWayBroken(end);
}

/**
 * Do bridges allow a step between two neighbouring tiles? The deck of a bridge can only be
 * entered and left at its ends, not from the bank beside it.
 * @param from Tile where the unit stands.
 * @param to Neighbouring tile, also diagonally.
 * @return \c false if the step would lead over the side of a bridge.
 */
bool RtsIsStepAllowed(TileIndex from, TileIndex to)
{
	const bool from_deck = RtsIsBridgeDeck(from);
	const bool to_deck = RtsIsBridgeDeck(to);
	if (!from_deck && !to_deck) return true;

	const Axis axis = GetBridgeAxis(to_deck ? to : from);
	return axis == Axis::X ? TileY(from) == TileY(to) : TileX(from) == TileX(to);
}

/**
 * Height of the ground, or of the bridge the units walk on, at a position.
 * @param wx X in world pixels.
 * @param wy Y in world pixels.
 * @return Height in world pixels.
 */
int RtsGroundPixelZ(int wx, int wy)
{
	wx = Clamp<int>(wx, 0, Map::MaxX() * TILE_SIZE);
	wy = Clamp<int>(wy, 0, Map::MaxY() * TILE_SIZE);
	const TileIndex tile = TileVirtXY(wx, wy);
	if (RtsIsBridgeDeck(tile)) return GetBridgePixelHeight(GetSouthernBridgeEnd(tile));
	return GetSlopePixelZ(wx, wy, IsBridgeTile(tile));
}

/**
 * Movement cost of a tile. All kinds of units can move on the same tiles, only the costs differ.
 * @param tile The tile.
 * @param type The kind of unit.
 * @return Cost relative to #RTS_COST_NORMAL, or 0 if units cannot walk there.
 */
uint RtsTileMoveCost(TileIndex tile, RtsUnitType type)
{
	if (type >= RtsUnitType::Train) return 0;
	const RtsMoveInfo &mi = _rts_move_info[to_underlying(type)];

	if (tile >= Map::Size() || !IsValidTile(tile)) return 0;

	uint cost;
	switch (GetTileType(tile)) {
		case TileType::Clear:
			cost = (IsClearGround(tile, ClearGround::Grass) || IsClearGround(tile, ClearGround::Desert)) ? mi.open : mi.open + 1;
			break;

		case TileType::Trees:
			cost = mi.trees;
			break;

		case TileType::Railway:
			if (IsRailDepotTile(tile)) return 0;
			cost = mi.open;
			break;

		case TileType::Road:
			if (IsRoadDepotTile(tile)) return 0;
			cost = RtsIsWayBroken(tile) ? mi.open : mi.road;
			break;

		case TileType::Station:
			/* Platforms and drive-through stops are open; station buildings, docks, airports are not. */
			if (!IsRailStationTile(tile) && !IsRailWaypointTile(tile) && !IsDriveThroughStopTile(tile)) return 0;
			cost = mi.road;
			break;

		case TileType::Water:
			/* Water is impassable, except on a bridge. */
			return RtsIsBridgeDeck(tile) ? mi.road : 0;

		case TileType::TunnelBridge:
			cost = mi.road;
			break;

		case TileType::Object:
			if (!IsObjectType(tile, OBJECT_OWNED_LAND)) return 0;
			cost = mi.open;
			break;

		default:
			/* Houses, industries, water and the map border. */
			return 0;
	}

	Slope slope = GetTileSlope(tile);
	if (IsSteepSlope(slope)) {
		cost += 4 * mi.slope;
	} else if (slope != SLOPE_FLAT) {
		cost += mi.slope;
	}
	return cost;
}

/**
 * Cost of a tile for planning a path. Vehicles avoid driving along railways, where trains would ram them.
 * @param tile The tile.
 * @param type The kind of unit.
 * @return The cost, or 0 if units cannot walk there.
 */
static uint RtsTilePathCost(TileIndex tile, RtsUnitType type)
{
	const uint cost = RtsTileMoveCost(tile, type);
	if (cost == 0 || type == RtsUnitType::Infantry) return cost;
	const bool tracks = IsTileType(tile, TileType::Railway) || (IsTileType(tile, TileType::Station) && HasStationRail(tile));
	return tracks ? cost + RTS_TRACK_COST : cost;
}

/**
 * Walking speed on a tile.
 * @param tile The tile.
 * @param type The kind of unit.
 * @return Speed in RTS units per tick.
 */
int RtsWalkSpeed(TileIndex tile, RtsUnitType type)
{
	uint cost = RtsTileMoveCost(tile, type);
	if (cost == 0) cost = RTS_COST_NORMAL;
	return std::max<int>(2, _rts_move_info[to_underlying(type)].speed / cost);
}

/**
 * Speed of soldiers on a tile: a third slower than people without weapons, so trains and buses are worth it.
 * @param tile The tile.
 * @return Speed in RTS units per tick: 5 on roads, 4 on grass, 3 between trees.
 */
int RtsInfantrySpeed(TileIndex tile)
{
	return (RtsWalkSpeed(tile) * 2 + 1) / 3;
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
	uint32_t search; ///< Number of the search that wrote this entry; entries of older searches do not count.
	uint8_t cost; ///< Movement cost of the tile, 0 if units cannot walk there. Kept here because a search asks for it up to 16 times.
	bool deck; ///< Is the tile a bridge deck, see RtsIsBridgeDeck()?
	bool closed; ///< Has the tile been expanded?
};

/** Scratch memory of the path finder, one entry per tile of the map. Not part of the game state. */
static std::vector<RtsNodeInfo> _rts_path_nodes;
/** Number of the current search in #_rts_path_nodes. */
static uint32_t _rts_path_search = 0;
/** Tiles looked at by all searches so far, see RtsGetPathWork(). */
static uint64_t _rts_path_work = 0;

/**
 * How much work the path finder has done. It depends only on the searches, so it is the same on every client.
 * @return Number of tiles looked at since the program started. Only differences have a meaning.
 */
uint64_t RtsGetPathWork()
{
	return _rts_path_work;
}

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
 * Weight of the heuristic. Short paths are the cheapest possible. For long ones that would mean
 * looking at most of the map, so there a slightly longer path is accepted.
 * @param from Start tile.
 * @param to Destination tile.
 * @return Weight in percent.
 */
static uint RtsHeuristicPercent(TileIndex from, TileIndex to)
{
	return DistanceMax(from, to) < RTS_PATHFIND_FAR ? 100 : 140;
}

/**
 * Find a walking path between two tiles.
 * When the destination cannot be reached, the path leads to the reachable tile closest to it.
 * @param from Start tile (does not need to be walkable).
 * @param to Destination tile.
 * @param type The kind of unit.
 * @return Tiles to walk through, not including \a from. Empty if there is nowhere to go.
 */
std::vector<TileIndex> RtsFindPath(TileIndex from, TileIndex to, RtsUnitType type)
{
	std::vector<TileIndex> path;
	if (from == to) return path;

	/* Neighbours in a fixed order: the four straight ones first, then the diagonals. */
	static const int8_t dxs[8] = { 1, 0, -1, 0, 1, -1, -1, 1 };
	static const int8_t dys[8] = { 0, 1, 0, -1, 1, 1, -1, -1 };

	std::vector<RtsNodeInfo> &nodes = _rts_path_nodes;
	if (nodes.size() != Map::Size() || _rts_path_search == UINT32_MAX) {
		nodes.assign(Map::Size(), RtsNodeInfo{});
		_rts_path_search = 0;
	}
	const uint32_t search = ++_rts_path_search;
	const uint percent = RtsHeuristicPercent(from, to);
	std::priority_queue<RtsOpenNode> open;

	/* Get the entry of a tile, and look at the tile when this search sees it for the first time. */
	auto get_node = [&nodes, search, type](TileIndex tile) -> RtsNodeInfo & {
		RtsNodeInfo &node = nodes[tile.base()];
		if (node.search != search) node = { UINT32_MAX, tile.base(), search, ClampTo<uint8_t>(RtsTilePathCost(tile, type)), RtsIsBridgeDeck(tile), false };
		return node;
	};

	uint32_t best_tile = from.base();
	uint32_t best_h = RtsHeuristic(from, to) * percent / 100;
	get_node(from).g = 0;
	open.push({ best_h, best_h, from.base() });
	uint32_t best_g = 0;
	uint expanded = 0;
	bool found = false;

	const uint max_nodes = DistanceMax(from, to) < RTS_PATHFIND_FAR ? RTS_PATHFIND_MAX_NODES : RTS_PATHFIND_MAX_NODES_FAR;
	while (!open.empty() && expanded < max_nodes) {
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

		const uint32_t g = info.g;
		const bool from_deck = info.deck;
		int x = TileX(TileIndex{cur.tile});
		int y = TileY(TileIndex{cur.tile});

		for (int i = 0; i < 8; i++) {
			int nx = x + dxs[i];
			int ny = y + dys[i];
			if (nx < 0 || ny < 0 || nx >= static_cast<int>(Map::SizeX()) || ny >= static_cast<int>(Map::SizeY())) continue;

			TileIndex next = TileXY(nx, ny);
			RtsNodeInfo &node = get_node(next);
			if (node.cost == 0) continue;
			if ((from_deck || node.deck) && !RtsIsStepAllowed(TileIndex{cur.tile}, next)) continue;

			bool diagonal = (dxs[i] != 0 && dys[i] != 0);
			if (diagonal) {
				/* Do not cut corners of houses and other obstacles. */
				if (get_node(TileXY(nx, y)).cost == 0 || get_node(TileXY(x, ny)).cost == 0) continue;
			}

			const uint32_t ng = g + node.cost * (diagonal ? 14 : 10);
			if (node.closed || node.g <= ng) continue;
			node.g = ng;
			node.parent = cur.tile;
			uint32_t h = RtsHeuristic(next, to) * percent / 100;
			open.push({ ng + h, h, next.base() });
		}
	}

	_rts_path_work += expanded;

	uint32_t end = found ? to.base() : best_tile;
	for (uint32_t t = end; t != from.base(); t = nodes[t].parent) {
		path.push_back(TileIndex{t});
	}
	std::reverse(path.begin(), path.end());
	return path;
}

/**
 * Tile below a position in RTS units, clamped to the map.
 * @param x X in RTS units.
 * @param y Y in RTS units.
 * @return The tile.
 */
static TileIndex RtsTileAtUnits(int32_t x, int32_t y)
{
	int tx = Clamp(x / RTS_TILE_UNITS, 0, static_cast<int>(Map::MaxX()));
	int ty = Clamp(y / RTS_TILE_UNITS, 0, static_cast<int>(Map::MaxY()));
	return TileXY(tx, ty);
}

/**
 * Can a squad walk in a straight line between two points?
 * The line is tested with some width, so soldiers walking next to the line do not clip
 * obstacles: the points along the line are tested with a small square around them.
 * The square is smaller than a tile, so every tile it touches contains one of its corners.
 * @param ax Start X in RTS units.
 * @param ay Start Y in RTS units.
 * @param bx End X in RTS units.
 * @param by End Y in RTS units.
 * @param start_tile Tile where the squad stands now; it is only required to be walkable.
 * @param max_cost Highest tile cost allowed on the line, so a shortcut does not leave a road for worse ground.
 * @param type The kind of unit.
 * @return \c true if the line is free.
 */
static bool RtsCanWalkStraight(int32_t ax, int32_t ay, int32_t bx, int32_t by, TileIndex start_tile, uint max_cost, RtsUnitType type)
{
	int64_t dx = bx - ax;
	int64_t dy = by - ay;
	int64_t steps = std::max(std::abs(dx), std::abs(dy)) / RTS_LINE_STEP + 1;

	for (int64_t i = 0; i <= steps; i++) {
		int32_t px = ax + static_cast<int32_t>(dx * i / steps);
		int32_t py = ay + static_cast<int32_t>(dy * i / steps);
		for (int corner = 0; corner < 4; corner++) {
			int32_t cx = px + ((corner & 1) != 0 ? RTS_LINE_MARGIN : -RTS_LINE_MARGIN);
			int32_t cy = py + ((corner & 2) != 0 ? RTS_LINE_MARGIN : -RTS_LINE_MARGIN);
			TileIndex t = RtsTileAtUnits(cx, cy);
			uint cost = RtsTilePathCost(t, type);
			if (cost == 0) return false;
			if (cost > max_cost && t != start_tile) return false;
			/* On a bridge only straight ahead. */
			if (RtsIsBridgeDeck(t) && (GetBridgeAxis(t) == Axis::X ? dy : dx) != 0) return false;
		}
	}
	return true;
}

/**
 * Turn a path from the path finder (neighbouring tiles) into a few waypoints that can be
 * walked in straight lines. Without this, a squad going at an angle other than the eight
 * directions walks a zigzag from tile to tile and keeps changing direction.
 * Waypoints are only skipped when the straight line is free of obstacles and crosses no
 * ground more expensive than the skipped part of the path (so squads keep to roads).
 * @param from_x Current X of the squad in RTS units.
 * @param from_y Current Y of the squad in RTS units.
 * @param[in,out] path The path; tiles are removed from it.
 * @param type The kind of unit.
 */
void RtsSmoothPath(int32_t from_x, int32_t from_y, std::vector<TileIndex> &path, RtsUnitType type)
{
	if (path.size() < 2) return;

	const TileIndex start_tile = RtsTileAtUnits(from_x, from_y);
	auto centre = [](TileIndex t) {
		return std::pair<int32_t, int32_t>{ static_cast<int32_t>(TileX(t)) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2, static_cast<int32_t>(TileY(t)) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2 };
	};

	std::vector<TileIndex> result;
	int32_t cx = from_x;
	int32_t cy = from_y;
	TileIndex cur_tile = start_tile;
	size_t i = 0;
	while (i < path.size()) {
		/* Go as far along the path as a straight line allows. */
		size_t best = i;
		uint max_cost = RtsTilePathCost(path[i], type);
		size_t last = std::min(path.size() - 1, i + RTS_SMOOTH_MAX_SKIP);
		for (size_t j = i + 1; j <= last; j++) {
			max_cost = std::max(max_cost, RtsTilePathCost(path[j], type));
			auto [tx, ty] = centre(path[j]);
			if (!RtsCanWalkStraight(cx, cy, tx, ty, cur_tile, max_cost, type)) break;
			best = j;
		}

		result.push_back(path[best]);
		std::tie(cx, cy) = centre(path[best]);
		cur_tile = path[best];
		i = best + 1;
	}
	path = std::move(result);
}
