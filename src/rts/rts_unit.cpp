/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_unit.cpp Squads and soldiers: the RTS units walking on the map.
 *
 * Movement model: the squad has an anchor point (the centre of its formation) that
 * walks along the path found by the path finder, in straight lines from waypoint to
 * waypoint. Every soldier walks to its own spot in the formation around the anchor.
 * The formation turns with the squad.
 *
 * Positions are much finer than a pixel (1/16 world pixel), and soldiers are drawn at
 * their exact position, so they glide smoothly instead of hopping from pixel to pixel.
 *
 * All of this runs in the game loop on every client, so only integer maths is used,
 * and squads and soldiers are always processed in pool order.
 */

#include "../stdafx.h"
#include "../core/pool_func.hpp"
#include "../core/random_func.hpp"
#include "../company_base.h"
#include "../direction_func.h"
#include "../landscape.h"
#include "../map_func.h"
#include "../viewport_func.h"
#include "../zoom_func.h"
#include "../timer/timer_game_tick.h"
#include "rts_unit.h"
#include "rts_artillery.h"
#include "rts_building.h"
#include "rts_civilian.h"
#include "rts_combat.h"
#include "rts_cover.h"
#include "rts_effects.h"
#include "rts_pathfind.h"
#include "rts_ride.h"
#include "rts_sound.h"
#include "rts_gui.h"
#include "rts_town.h"
#include "rts_traffic.h"
#include "rts_train.h"
#include "rts_vehicle.h"
#include "rts_ways.h"

#include "../safeguards.h"

/** Size of a world pixel in viewport coordinates, as a signed number. */
static constexpr int RTS_ZB = static_cast<int>(ZOOM_BASE);

SquadPool _squad_pool("Squad");
INSTANTIATE_POOL_METHODS(Squad)

SoldierPool _soldier_pool("Soldier");
INSTANTIATE_POOL_METHODS(Soldier)

/** Distance between soldiers in the formation, in RTS units (4.5 world pixels). */
static constexpr int RTS_FORMATION_SPACING = 72;
/** Number of soldiers in a row of the formation. */
static constexpr uint RTS_FORMATION_COLUMNS = 3;
/** Distance between soldiers in a firing line, in RTS units (6 world pixels). */
static constexpr int RTS_LINE_SPACING = 96;
/** Most soldiers in one firing line; bigger squads stand in two lines. */
static constexpr uint RTS_LINE_MAX_WIDTH = 8;
/** A squad attacking a target stops when the target is this part of its range away (in 1/4). */
static constexpr int RTS_ATTACK_STOP_RANGE_QUARTERS = 3;
/** How often (in ticks) a squad looks for a closer enemy, and an attacking squad checks its path. */
static constexpr uint RTS_SQUAD_THINK_INTERVAL = 16;
/** Soldiers walk this much faster than their squad, so they can catch up. */
static constexpr int RTS_SOLDIER_CATCH_UP_SPEED = 2;
/** Maximum number of paths planned in one tick, to keep the game loop fast. */
static constexpr uint RTS_PATHS_PER_TICK = 4;
/** No more paths are planned in a tick after the path finder looked at this many tiles: one long path on a big map is enough. */
static constexpr uint64_t RTS_PATH_WORK_PER_TICK = 10000;
/** The squad faces the first waypoint at least this far away (in RTS units, along X or Y), so short zigzags do not turn the formation. */
static constexpr int RTS_FACING_LOOKAHEAD = RTS_TILE_UNITS;
/** A soldier needs to be this far from its spot (in RTS units) before it turns to walk there. */
static constexpr int RTS_SOLDIER_TURN_DISTANCE = RTS_SUBPIXELS;
/** Maximum number of squads that choose posts for their soldiers in one tick, to keep the game loop fast. */
static constexpr uint RTS_POSTS_PER_TICK = 2;
/** A fighting squad checks the posts of its soldiers this often (in ticks), as the enemy moves and soldiers fall. */
static constexpr uint RTS_POSTS_FIGHT_INTERVAL = 64;
/** A standing squad without enemies checks the posts of its soldiers this often (in ticks), e.g. after a house collapsed. */
static constexpr uint RTS_POSTS_IDLE_INTERVAL = 256;
/** A digging soldier throws up a puff of dirt this often (in ticks); only for the picture. */
static constexpr uint RTS_DIG_DUST_INTERVAL = 20;
/** Engineers stand this far from the charge they place or the hole they fill (RTS units, 4 world pixels). */
static constexpr int RTS_WAY_CIRCLE = 64;
/** Engineers dig trenches this many times faster than other soldiers. */
static constexpr uint RTS_ENGINEER_DIG_SPEED = 3;
/** Step when checking that a soldier can walk straight from one point to another, in RTS units (2 world pixels). */
static constexpr int RTS_WALK_CHECK_STEP = 32;

/** Paths that may still be planned in the current tick. */
static uint _rts_path_budget = 0;
/** Value of RtsGetPathWork() at the start of the current tick. */
static uint64_t _rts_path_work_start = 0;
/** Squads that may still choose posts in the current tick. */
static uint _rts_post_budget = 0;

/**
 * Integer square root of a 64 bit number (rounded down).
 * @param num The number.
 * @return The square root.
 */
uint64_t RtsIntSqrt(uint64_t num)
{
	uint64_t res = 0;
	uint64_t bit = 1ULL << 62;
	while (bit > num) bit >>= 2;
	while (bit != 0) {
		if (num >= res + bit) {
			num -= res + bit;
			res = (res >> 1) + bit;
		} else {
			res >>= 1;
		}
		bit >>= 2;
	}
	return res;
}

/**
 * Turn a movement vector into one of the 8 directions.
 * @param dx Movement along X.
 * @param dy Movement along Y.
 * @return The direction, or Direction::Invalid for a zero vector.
 */
Direction RtsVectorToDirection(int64_t dx, int64_t dy)
{
	/* A component counts if it is at least ~40% of the other one (tan 22.5 degrees). */
	int sx = (std::abs(dx) * 5 > std::abs(dy) * 2) ? (dx > 0 ? 1 : -1) : 0;
	int sy = (std::abs(dy) * 5 > std::abs(dx) * 2) ? (dy > 0 ? 1 : -1) : 0;
	static const Direction table[3][3] = {
		/* sx = -1 */ { Direction::N, Direction::NE, Direction::E },
		/* sx =  0 */ { Direction::NW, Direction::Invalid, Direction::SE },
		/* sx = +1 */ { Direction::W, Direction::SW, Direction::S },
	};
	return table[sx + 1][sy + 1];
}

/**
 * Unit vector of a direction, scaled by 256.
 * @param dir The direction.
 * @return The vector.
 */
Point RtsDirectionVector(Direction dir)
{
	TileIndexDiffC diff = TileIndexDiffCByDir(dir);
	int scale = (diff.x != 0 && diff.y != 0) ? 181 : 256; // 181/256 ~ 1/sqrt(2)
	return { diff.x * scale, diff.y * scale };
}

/**
 * Turn towards a movement vector, but keep the current direction while the vector is less
 * than 30 degrees away from it. Directions are 45 degrees apart, so the switch happens at
 * 22.5 degrees; the extra margin stops units from flickering between two directions when
 * they walk at an angle close to that border.
 * @param cur The current direction.
 * @param dx Movement along X.
 * @param dy Movement along Y.
 * @return The new direction.
 */
Direction RtsTurnTowards(Direction cur, int64_t dx, int64_t dy)
{
	if (dx == 0 && dy == 0) return cur;

	if (IsValidDirection(cur)) {
		Point f = RtsDirectionVector(cur);
		int64_t dot = dx * f.x + dy * f.y;
		int64_t len = static_cast<int64_t>(RtsIntSqrt(static_cast<uint64_t>(dx * dx + dy * dy)));
		/* cos(30 degrees) ~ 0.866; f is 256 long. */
		if (dot > 0 && dot * 1000 >= len * 256 * 866) return cur;
	}

	Direction dir = RtsVectorToDirection(dx, dy);
	return dir == Direction::Invalid ? cur : dir;
}

/**
 * Can a soldier walk in a straight line from one point to another, without walking into a house or another obstacle?
 * @param x1 X of the start in RTS units.
 * @param y1 Y of the start in RTS units.
 * @param x2 X of the end in RTS units.
 * @param y2 Y of the end in RTS units.
 * @return \c true if every tile on the way is walkable (the start tile is not checked).
 */
bool RtsIsStraightWalkable(int32_t x1, int32_t y1, int32_t x2, int32_t y2)
{
	const int64_t dx = static_cast<int64_t>(x2) - x1;
	const int64_t dy = static_cast<int64_t>(y2) - y1;
	const int64_t len = static_cast<int64_t>(RtsIntSqrt(static_cast<uint64_t>(dx * dx + dy * dy)));
	TileIndex last = RtsTileAt(x1, y1);
	for (int64_t d = RTS_WALK_CHECK_STEP; d < len + RTS_WALK_CHECK_STEP; d += RTS_WALK_CHECK_STEP) {
		const int64_t step = std::min(d, len);
		const TileIndex tile = RtsTileAt(x1 + static_cast<int32_t>(dx * step / std::max<int64_t>(len, 1)), y1 + static_cast<int32_t>(dy * step / std::max<int64_t>(len, 1)));
		if (tile == last) continue;
		last = tile;
		if (!RtsIsTileWalkable(tile)) return false;
	}
	return true;
}

/**
 * Tile below a position in RTS units, clamped to the map.
 * @param x X in RTS units.
 * @param y Y in RTS units.
 * @return The tile.
 */
TileIndex RtsTileAt(int32_t x, int32_t y)
{
	int tx = Clamp(x / RTS_TILE_UNITS, 0, static_cast<int>(Map::MaxX()));
	int ty = Clamp(y / RTS_TILE_UNITS, 0, static_cast<int>(Map::MaxY()));
	return TileXY(tx, ty);
}

/**
 * Height of the ground at a position, interpolated between world pixels so it changes smoothly on slopes.
 * Only used for drawing.
 * @param x X in RTS units.
 * @param y Y in RTS units.
 * @return The height in RTS units (1/16 world pixel).
 */
int32_t RtsGroundHeight(int32_t x, int32_t y)
{
	x = std::max(x, 0);
	y = std::max(y, 0);
	const int wx = x / RTS_SUBPIXELS;
	const int wy = y / RTS_SUBPIXELS;
	const int fx = x % RTS_SUBPIXELS;
	const int fy = y % RTS_SUBPIXELS;

	auto height = [&](int px, int py) { return RtsGroundPixelZ(px, py); };
	const int z00 = height(wx, wy);
	const int z10 = height(wx + 1, wy);
	const int z01 = height(wx, wy + 1);
	const int z11 = height(wx + 1, wy + 1);
	if (z00 == z10 && z00 == z01 && z00 == z11) return z00 * RTS_SUBPIXELS;

	constexpr int S = RTS_SUBPIXELS;
	return (z00 * (S - fx) * (S - fy) + z10 * fx * (S - fy) + z01 * (S - fx) * fy + z11 * fx * fy) / S;
}

/**
 * Division that rounds towards minus infinity, also for negative numbers.
 * @param a The dividend.
 * @param b The divisor, positive.
 * @return The rounded down quotient.
 */
static constexpr int32_t RtsFloorDiv(int32_t a, int32_t b)
{
	return (a >= 0) ? a / b : -((-a + b - 1) / b);
}

/**
 * Squared distance between two points.
 * @param x1 X of the first point.
 * @param y1 Y of the first point.
 * @param x2 X of the second point.
 * @param y2 Y of the second point.
 * @return The squared distance.
 */
int64_t RtsDistanceSquared(int32_t x1, int32_t y1, int32_t x2, int32_t y2)
{
	const int64_t dx = static_cast<int64_t>(x2) - x1;
	const int64_t dy = static_cast<int64_t>(y2) - y1;
	return dx * dx + dy * dy;
}

/**
 * Position on screen of a point, like RemapCoords() but with the exact position instead of whole world pixels.
 * @param x X in RTS units.
 * @param y Y in RTS units.
 * @param height Height in RTS units (1/16 world pixel).
 * @return Position in viewport coordinates.
 */
Point RtsToScreen(int32_t x, int32_t y, int32_t height)
{
	return { RtsFloorDiv((y - x) * 2 * RTS_ZB, RTS_SUBPIXELS), RtsFloorDiv((y + x - height) * RTS_ZB, RTS_SUBPIXELS) };
}

/* ---------------------------------------------------------------------------------------------- */
/* Soldier                                                                                          */
/* ---------------------------------------------------------------------------------------------- */

Soldier::~Soldier()
{
	if (CleaningPool()) return;
	RtsFreeSeat(this);
	this->MarkDirty();
}

/** @return The tile the soldier stands on. */
TileIndex Soldier::GetTile() const
{
	return RtsTileAt(this->x, this->y);
}

/**
 * Walk towards a point.
 * @param tx Target X in RTS units.
 * @param ty Target Y in RTS units.
 * @param speed Maximum distance to walk, in RTS units.
 */
void Soldier::Step(int32_t tx, int32_t ty, int speed)
{
	int64_t dx = tx - this->x;
	int64_t dy = ty - this->y;
	if (dx == 0 && dy == 0) {
		this->moving = false;
		return;
	}

	int64_t dist = std::max<int64_t>(1, RtsIntSqrt(static_cast<uint64_t>(dx * dx + dy * dy)));
	int32_t nx, ny;
	if (dist <= speed) {
		nx = tx;
		ny = ty;
	} else {
		nx = this->x + static_cast<int32_t>(dx * speed / dist);
		ny = this->y + static_cast<int32_t>(dy * speed / dist);
	}

	/* Do not walk into houses and other obstacles on the way to the spot. */
	TileIndex cur_tile = this->GetTile();
	TileIndex new_tile = RtsTileAt(nx, ny);
	if (new_tile != cur_tile && !RtsIsTileWalkable(new_tile) && RtsIsTileWalkable(cur_tile)) {
		this->moving = false;
		return;
	}

	this->x = nx;
	this->y = ny;
	if (dist >= RTS_SOLDIER_TURN_DISTANCE) this->direction = RtsTurnTowards(this->direction, dx, dy);
	this->moving = true;
	this->anim++;
}

/** Recompute the drawing cache (height and screen position) and redraw the soldier if it changed. */
void Soldier::UpdateDrawCache()
{
	int32_t height = RtsGroundHeight(this->x, this->y);
	this->z = RtsFloorDiv(height, RTS_SUBPIXELS);

	this->screen = RtsToScreen(this->x, this->y, height);

	/* Generous box around the sprite: soldier, health bar and cover marks above the head, selection ring below the feet. */
	const Point &pt = this->screen;
	Rect r;
	if (this->IsVehicle()) {
		r.left = pt.x - 24 * RTS_ZB;
		r.right = pt.x + 24 * RTS_ZB;
		r.top = pt.y - 32 * RTS_ZB;
		r.bottom = pt.y + 14 * RTS_ZB;
	} else {
		r.left = pt.x - 12 * RTS_ZB;
		r.right = pt.x + 12 * RTS_ZB;
		r.top = pt.y - 19 * RTS_ZB;
		r.bottom = pt.y + 5 * RTS_ZB;
	}

	if (r.left != this->coord.left || r.top != this->coord.top) {
		this->MarkDirty();
		this->coord = r;
		this->MarkDirty();
	} else if (this->moving || this->digging) {
		/* Same place, but the animation frame may have changed. */
		this->MarkDirty();
	}
}

/** Redraw the soldier on all viewports. */
void Soldier::MarkDirty() const
{
	if (this->coord.left > this->coord.right) return;
	MarkAllViewportsDirty(this->coord.left, this->coord.top, this->coord.right, this->coord.bottom);
}

/* ---------------------------------------------------------------------------------------------- */
/* Squad                                                                                            */
/* ---------------------------------------------------------------------------------------------- */

Squad::~Squad()
{
	RtsDeselectSquad(this->index);
	if (CleaningPool()) return;

	/* Nobody disappears with a carrier. */
	if (this->IsVehicle()) RtsLetPassengersOut(this);
	if (this->type == RtsUnitType::Train) RtsRemoveTrain(this);

	for (SoldierID id : this->soldiers) {
		delete Soldier::GetIfValid(id);
	}

	/* Nobody fights this squad any more. */
	for (Squad *sq : Squad::Iterate()) {
		if (sq->target == this->index) {
			RtsOnSquadOrderChanged(sq);
			sq->target = SquadID::Invalid();
		}
		if (sq->enemy == this->index) sq->enemy = SquadID::Invalid();
		if (sq->board == this->index) sq->board = SquadID::Invalid();
	}
}

/** @return The tile with the centre of the formation. */
TileIndex Squad::GetTile() const
{
	return RtsTileAt(this->x, this->y);
}

/**
 * Where a soldier should stand in the formation, around the squad's anchor.
 * Formation: rows of three across the walking direction, centred on the anchor.
 * @param slot The soldier's place in the formation.
 * @return Position in RTS units.
 */
Point Squad::GetFormationSpot(uint slot) const
{
	uint count = static_cast<uint>(this->soldiers.size());
	if (count <= 1) return { this->x, this->y };

	/* Offsets in half spacings, so odd rows can be centred without fractions. */
	int side;
	int back;
	int spacing;
	if (this->IsInFiringLine()) {
		/* Firing line: everybody can shoot. A second line stands behind the gaps of the first. */
		uint per_row = count <= RTS_LINE_MAX_WIDTH ? count : (count + 1) / 2;
		uint row = slot / per_row;
		uint col = slot % per_row;
		uint in_row = std::min(per_row, count - row * per_row);
		side = 2 * static_cast<int>(col) - static_cast<int>(in_row - 1) + static_cast<int>(row);
		back = 2 * static_cast<int>(row);
		spacing = RTS_LINE_SPACING;
	} else {
		/* Marching: rows of three across the walking direction, centred on the anchor. */
		uint rows = (count + RTS_FORMATION_COLUMNS - 1) / RTS_FORMATION_COLUMNS;
		uint row = slot / RTS_FORMATION_COLUMNS;
		uint col = slot % RTS_FORMATION_COLUMNS;
		uint in_row = std::min(RTS_FORMATION_COLUMNS, count - row * RTS_FORMATION_COLUMNS);
		side = 2 * static_cast<int>(col) - static_cast<int>(in_row - 1);
		back = 2 * static_cast<int>(row) - static_cast<int>(rows - 1);
		spacing = RTS_FORMATION_SPACING;
	}

	Point fwd = RtsDirectionVector(this->facing);
	Point right = RtsDirectionVector(ChangeDir(this->facing, DirDiff::Right90));

	int64_t ox = (static_cast<int64_t>(side) * right.x - static_cast<int64_t>(back) * fwd.x) * spacing / 512;
	int64_t oy = (static_cast<int64_t>(side) * right.y - static_cast<int64_t>(back) * fwd.y) * spacing / 512;
	return { this->x + static_cast<int32_t>(ox), this->y + static_cast<int32_t>(oy) };
}

/**
 * Does the squad stand in a firing line? It does when it stands still and fights an enemy squad,
 * or was ordered to shoot at a civilian or a house.
 * @return \c true if in a firing line.
 */
bool Squad::IsInFiringLine() const
{
	return this->state == SquadState::Idle && (Squad::IsValidID(this->enemy) || this->fire_civ != CivilianID::Invalid() || this->fire_tile != INVALID_TILE);
}

/**
 * Where a soldier should stand, squeezed towards the anchor when its formation spot is
 * inside a house or another obstacle (for example when walking along a street).
 * @param slot The soldier's place in the formation.
 * @return Position in RTS units.
 */
Point Squad::GetWalkableFormationSpot(uint slot) const
{
	Point spot = this->GetFormationSpot(slot);
	if (RtsIsTileWalkable(RtsTileAt(spot.x, spot.y))) return spot;

	Point half = { this->x + (spot.x - this->x) / 2, this->y + (spot.y - this->y) / 2 };
	if (RtsIsTileWalkable(RtsTileAt(half.x, half.y))) return half;

	return { this->x, this->y };
}

/** Plan a path to the destination. */
void Squad::PlanPath()
{
	TileIndex from = this->GetTile();
	TileIndex goal = RtsNearestWalkableTile(this->dest, 3);
	if (goal == INVALID_TILE) goal = this->dest;

	this->ClearPosts();
	this->path = RtsFindPath(from, goal, this->type);
	if (this->seek_ride) {
		this->seek_ride = false;
		RtsOnSquadOrderChanged(this);
		const uint searches = RtsPlanRide(this, goal, this->path);
		_rts_path_budget -= std::min(_rts_path_budget, searches);
		RtsOnSquadOrderChanged(this);
	}
	if (this->path.empty()) this->path.push_back(from); // Already there: just line up on the tile centre.
	RtsSmoothPath(this->x, this->y, this->path, this->type);
	this->path_pos = 0;
	this->seg_x = this->x;
	this->seg_y = this->y;
	this->seg_done = 0;
	this->state = SquadState::Moving;
}

/** Turn the formation towards where the path goes. */
void Squad::UpdateFacing()
{
	/* Look at the first waypoint that is not too close, so short zigzags do not turn the formation. */
	uint look = this->path_pos;
	int64_t lx = 0;
	int64_t ly = 0;
	for (; look < this->path.size(); look++) {
		lx = TileX(this->path[look]) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2 - this->x;
		ly = TileY(this->path[look]) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2 - this->y;
		if (std::max(std::abs(lx), std::abs(ly)) >= RTS_FACING_LOOKAHEAD) break;
	}
	/* Close to the destination: keep the formation as it is. */
	if (std::abs(lx) + std::abs(ly) < RTS_TILE_UNITS / 2) return;

	this->facing = RtsTurnTowards(this->facing, lx, ly);
}

/**
 * Walk the anchor along the path. Each piece of the path is a straight line: the position is
 * computed from the start of the piece and the distance walked on it, so rounding errors do
 * not pile up and the squad does not drift off the line.
 * @param remaining Distance to walk in this tick, in RTS units.
 */
void Squad::Advance(int remaining)
{
	this->UpdateFacing();

	while (remaining > 0 && this->path_pos < this->path.size()) {
		TileIndex next = this->path[this->path_pos];
		int32_t tx = TileX(next) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2;
		int32_t ty = TileY(next) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2;

		int64_t sdx = tx - this->seg_x;
		int64_t sdy = ty - this->seg_y;
		int64_t len = static_cast<int64_t>(RtsIntSqrt(static_cast<uint64_t>(sdx * sdx + sdy * sdy)));

		int32_t nx, ny;
		int64_t done = this->seg_done + remaining;
		bool reached = done >= len;
		if (reached) {
			nx = tx;
			ny = ty;
		} else {
			nx = this->seg_x + static_cast<int32_t>(sdx * done / len);
			ny = this->seg_y + static_cast<int32_t>(sdy * done / len);
		}

		TileIndex new_tile = RtsTileAt(nx, ny);
		if (new_tile != this->GetTile() && !RtsIsTileWalkable(new_tile)) {
			/* Something was built on our way. */
			this->state = SquadState::NeedPath;
			return;
		}

		this->x = nx;
		this->y = ny;
		if (reached) {
			remaining = static_cast<int>(done - len);
			this->path_pos++;
			this->seg_x = tx;
			this->seg_y = ty;
			this->seg_done = 0;
		} else {
			remaining = 0;
			this->seg_done = static_cast<int32_t>(done);
		}
	}

	if (this->path_pos >= this->path.size()) {
		/* Arrived. */
		this->Stop();
	}
}

/** Forget all orders except the walk itself. Call RtsOnSquadOrderChanged() before and after. */
void Squad::ClearOrders()
{
	RtsCancelRide(this);
	this->target = SquadID::Invalid();
	this->fire_civ = CivilianID::Invalid();
	this->fire_tile = INVALID_TILE;
	this->dig_tiles.clear();
	this->board = SquadID::Invalid();
	this->board_wait = 0;
	this->enter = RtsBuildingID::Invalid();
	this->work = RtsBuildingID::Invalid();
	this->way = INVALID_TILE;
	this->way_repair = false;
	this->way_work = 0;
}

/**
 * Start walking to a tile, without changing the other orders.
 * @param tile The tile.
 */
void Squad::GoTo(TileIndex tile)
{
	RtsOnSquadOrderChanged(this);
	this->dest = tile;
	this->path.clear();
	this->path_dirs.clear();
	this->path_pos = 0;
	this->train_legs = 0;
	this->state = SquadState::NeedPath;
	RtsOnSquadOrderChanged(this);
}

/** Stop walking: forget the path and the destination. An attack order stays. */
void Squad::Stop()
{
	RtsOnSquadOrderChanged(this);
	this->state = SquadState::Idle;
	this->path.clear();
	this->path_dirs.clear();
	this->path_pos = 0;
	this->dest = INVALID_TILE;
	this->seg_x = this->x;
	this->seg_y = this->y;
	this->seg_done = 0;
	/* Look for good places around the spot where it stopped. */
	this->need_posts = true;
}

/** Forget the posts of the soldiers: they walk in formation again until new posts are chosen. */
void Squad::ClearPosts()
{
	for (SoldierID id : this->soldiers) {
		Soldier::Get(id)->has_post = false;
	}
}

/**
 * Where the danger is: the enemy squad it fights, or else far ahead in the direction it looks.
 * Soldiers look for cover against this point.
 * @param[out] tx X of the point in RTS units.
 * @param[out] ty Y of the point in RTS units.
 */
void Squad::GetThreatPoint(int32_t &tx, int32_t &ty) const
{
	const Squad *e = Squad::GetIfValid(this->enemy);
	if (e != nullptr) {
		tx = e->x;
		ty = e->y;
		return;
	}
	const Point f = RtsDirectionVector(this->facing);
	tx = this->x + f.x * 8 * RTS_TILE_UNITS / 256;
	ty = this->y + f.y * 8 * RTS_TILE_UNITS / 256;
}

/**
 * Where a soldier of a digging squad digs: on the trench line of one of the tiles that are not finished yet.
 * @param slot The soldier's place in the formation.
 * @return Position in RTS units.
 */
Point Squad::GetDigSpot(uint slot) const
{
	/* Fill the middle of each trench first. */
	static const uint spot_order[RTS_TRENCH_SPOTS] = { 1, 2, 0, 3 };

	TileIndex open[RTS_MAX_SQUAD_SIZE];
	uint n = 0;
	for (TileIndex tile : this->dig_tiles) {
		if (n < std::size(open) && RtsCanDigTrench(tile)) open[n++] = tile;
	}
	if (n == 0) return this->GetWalkableFormationSpot(slot);

	const TileIndex tile = open[slot % n];
	auto it = _rts_trenches.find(tile);
	const Direction facing = it != _rts_trenches.end() ? it->second.facing : this->dig_facing;
	return RtsTrenchPoint(tile, facing, spot_order[(slot / n) % RTS_TRENCH_SPOTS], RTS_TRENCH_SPOTS);
}

/**
 * Where a soldier should be: at his post or the place where he digs while the squad stands, else in the formation.
 * @param s The soldier.
 * @return Position in RTS units.
 */
Point Squad::GetSoldierSpot(const Soldier *s) const
{
	if (this->ride_state == RtsRideState::Boarding) return RtsGetRideSpot(this, s);
	if (this->state == SquadState::Idle) {
		if (this->ride_state == RtsRideState::Waiting && !Squad::IsValidID(this->enemy)) return RtsGetRideSpot(this, s);
		/* Next to the carrier: everybody to the door. */
		const Squad *c = Squad::GetIfValid(this->board);
		if (c != nullptr && this->board_wait > 0) return { c->x, c->y };
		/* The same at the pillbox. */
		const RtsBuilding *b = RtsBuilding::GetIfValid(this->enter);
		if (b != nullptr && this->board_wait > 0) return b->GetCentre();
		if (!this->dig_tiles.empty()) return this->GetDigSpot(s->slot);
		if (s->has_post) return { s->post_x, s->post_y };
	}
	return this->GetWalkableFormationSpot(s->slot);
}

/** A digging squad: stop digging when the whole trench is finished, or cannot be dug any more. */
void Squad::DigTick()
{
	for (TileIndex tile : this->dig_tiles) {
		if (RtsCanDigTrench(tile)) return;
	}
	this->dig_tiles.clear();
	/* Into the new trench. */
	this->need_posts = true;
}

/**
 * Choose the enemy squad to fight: the ordered target when it is close enough, else the nearest
 * enemy squad in range. A standing squad turns its firing line towards the enemy.
 */
void Squad::UpdateEnemy()
{
	const RtsWeaponInfo &wi = RtsGetWeaponInfo(this->weapon);
	const SquadID old_enemy = this->enemy;

	const Squad *t = Squad::GetIfValid(this->target);
	if (t != nullptr && t->IsAboard()) {
		/* The target got into a carrier: attack the carrier. */
		t = Squad::GetIfValid(t->carrier);
		if (t != nullptr && !RtsCanHurtUnit(this, t->type)) t = nullptr;
		if (t != nullptr) this->target = t->index;
	}
	if (t != nullptr && !RtsAreEnemies(this->owner, t->owner)) t = nullptr;
	/* Nobody runs after a train: the squad only goes where it was when the order was given. */
	if (t != nullptr && t->IsRiding() && RtsDistanceSquared(this->x, this->y, t->x, t->y) > static_cast<int64_t>(wi.range + RTS_TILE_UNITS) * (wi.range + RTS_TILE_UNITS)) t = nullptr;
	if (t == nullptr && this->target != SquadID::Invalid()) {
		RtsOnSquadOrderChanged(this);
		this->target = SquadID::Invalid();
	}

	/* An enemy is kept a bit beyond the range, so the squad does not switch back and forth at the border. */
	const int64_t keep = wi.range + RTS_TILE_UNITS;
	const int64_t acquire = wi.range + RTS_TILE_UNITS / 2;

	if (t != nullptr && RtsDistanceSquared(this->x, this->y, t->x, t->y) <= keep * keep) {
		this->enemy = t->index;
	} else {
		const Squad *e = Squad::GetIfValid(this->enemy);
		bool valid = e != nullptr && RtsCanBeShotAt(e) && RtsAreEnemies(this->owner, e->owner) && RtsDistanceSquared(this->x, this->y, e->x, e->y) <= keep * keep;
		/* There can be a lot of militia: it only looks around now and then. */
		const bool search = !valid && this->owner != RTS_MILITIA_OWNER;
		if (search || (TimerGameTick::counter + this->index.base()) % RTS_SQUAD_THINK_INTERVAL == 0) {
			/* Look for the nearest enemy squad. Enemies the weapon is not made for count as further away. */
			const Squad *best = nullptr;
			int64_t best_score = valid ? RtsDistanceSquared(this->x, this->y, e->x, e->y) * RtsTargetReluctance(this, e->type) : INT64_MAX;
			for (const Squad *o : Squad::Iterate()) {
				if (!RtsAreEnemies(this->owner, o->owner)) continue;
				const int64_t d = RtsDistanceSquared(this->x, this->y, o->x, o->y);
				if (d > acquire * acquire || !RtsCanBeShotAt(o)) continue;
				const int64_t score = d * RtsTargetReluctance(this, o->type);
				if (score < best_score) {
					best = o;
					best_score = score;
				}
			}
			if (best != nullptr) {
				this->enemy = best->index;
			} else if (!valid) {
				this->enemy = SquadID::Invalid();
			}
		}
	}

	const Squad *e = Squad::GetIfValid(this->enemy);
	if (e != nullptr && this->state == SquadState::Idle && !this->IsVehicle()) {
		this->facing = RtsTurnTowards(this->facing, e->x - this->x, e->y - this->y);
	}
	/* A new enemy, or none any more: the soldiers look for places against the new danger. */
	if (this->enemy != old_enemy) this->need_posts = true;
}

/**
 * Carry out an attack order: walk towards the target until it is in range and someone can shoot at it, then stop.
 */
void Squad::FollowTarget()
{
	const Squad *t = Squad::GetIfValid(this->target);
	if (t == nullptr) return;

	const RtsWeaponInfo &wi = RtsGetWeaponInfo(this->weapon);
	const int64_t stop_range = static_cast<int64_t>(wi.range) * RTS_ATTACK_STOP_RANGE_QUARTERS / 4;
	if (RtsDistanceSquared(this->x, this->y, t->x, t->y) <= stop_range * stop_range) {
		bool shooting = false;
		for (SoldierID id : this->soldiers) {
			if (RtsSoldierHasEnemyTarget(this, Soldier::Get(id))) {
				shooting = true;
				break;
			}
		}
		if (shooting) {
			if (this->state != SquadState::Idle) this->Stop();
			return;
		}
	}

	/* Too far, or nobody can see the target: walk towards it, following it when it moves. */
	/* Not too often: when the target cannot be reached, the path finder would run all the time. */
	if ((TimerGameTick::counter + this->index.base()) % RTS_SQUAD_THINK_INTERVAL != 0) return;
	const TileIndex goal = t->GetTile();
	bool replan;
	if (this->state == SquadState::Idle) {
		replan = goal != this->GetTile();
	} else {
		replan = this->state == SquadState::Moving && DistanceMax(goal, this->dest) > 1;
	}
	if (!replan) return;

	this->GoTo(goal);
}

/** Run one game tick of the squad and its soldiers. */
void Squad::Tick()
{
	if (this->IsAboard()) {
		this->RideAlong();
		return;
	}
	if (this->IsInBunker()) {
		this->BunkerTick();
		return;
	}

	if (this->ride_state != RtsRideState::None && RtsRideTick(this)) return;

	if (this->state == SquadState::NeedPath && _rts_path_budget > 0 && RtsGetPathWork() - _rts_path_work_start < RTS_PATH_WORK_PER_TICK) {
		_rts_path_budget--;
		if (this->type == RtsUnitType::Train) {
			this->PlanTrain();
		} else {
			this->PlanPath();
		}
	}
	if (this->type == RtsUnitType::Train) {
		this->TrainTick();
		return;
	}

	if (RtsGetWeaponInfo(this->weapon).IsArtillery()) {
		this->ArtilleryThink();
	} else {
		this->UpdateEnemy();
		this->FollowTarget();
		RtsSquadFollowFireOrder(this);
	}

	if (this->IsVehicle()) {
		this->VehicleTick();
		return;
	}

	this->FollowBoardOrder();
	if (this->IsAboard()) return;
	this->FollowEnterOrder();
	if (this->IsInBunker()) return;
	const bool at_building = this->FollowWorkOrder();
	Point way_place{};
	const bool at_way = !at_building && this->FollowWayOrder(way_place);
	const bool working = at_building || at_way;

	int squad_speed = 0;
	if (this->state == SquadState::Moving) {
		squad_speed = RtsInfantrySpeed(this->GetTile());
		this->Advance(squad_speed);
	}

	if (this->state == SquadState::Idle && !working) {
		if (!this->dig_tiles.empty()) this->DigTick();
		if (this->dig_tiles.empty() && !Squad::IsValidID(this->enemy) && (this->fire_civ != CivilianID::Invalid() || this->fire_tile != INVALID_TILE)) {
			/* Shooting at a civilian or a house, which do not shoot back: a firing line, so nobody stands in front of a friend. */
			this->ClearPosts();
		} else if (this->dig_tiles.empty()) {
			/* Standing: find good places for the soldiers, and check them now and then. */
			const uint interval = Squad::IsValidID(this->enemy) ? RTS_POSTS_FIGHT_INTERVAL : RTS_POSTS_IDLE_INTERVAL;
			const bool check = (TimerGameTick::counter + this->index.base()) % interval == 0 && (this->owner != RTS_MILITIA_OWNER || Squad::IsValidID(this->enemy));
			/* On a platform the soldiers stand where RtsGetRideSpot() tells them. */
			const bool waiting = this->ride_state >= RtsRideState::Waiting && !Squad::IsValidID(this->enemy);
			if ((this->need_posts || check) && !waiting && _rts_post_budget > 0) {
				_rts_post_budget--;
				this->ChoosePosts();
			}
		}
	}
	const bool digging = this->state == SquadState::Idle && !working && !this->dig_tiles.empty();
	RtsBuilding *site = at_building ? RtsBuilding::GetIfValid(this->work) : nullptr;

	for (SoldierID id : this->soldiers) {
		Soldier *s = Soldier::Get(id);
		/* Killed earlier in this tick: removed at the end of the tick. */
		if (!s->IsAlive() || s->seated) continue;

		Point spot = this->GetSoldierSpot(s);
		if (site != nullptr) {
			const Point wall = site->GetWorkSpot(this->x, this->y, s->slot, static_cast<uint>(this->soldiers.size()));
			spot = RtsIsTileWalkable(RtsTileAt(wall.x, wall.y)) ? wall : Point{ this->x, this->y };
		}
		if (at_way) {
			/* In a small circle around the charge or the hole. */
			const Point f = RtsDirectionVector(static_cast<Direction>(s->slot * 3 % 8));
			spot = { way_place.x + f.x * RTS_WAY_CIRCLE / 256, way_place.y + f.y * RTS_WAY_CIRCLE / 256 };
		}
		RtsGetDodgePoint(s, this->owner, spot);

		int speed = std::max(squad_speed, RtsInfantrySpeed(s->GetTile())) + RTS_SOLDIER_CATCH_UP_SPEED;
		s->Step(spot.x, spot.y, speed);
		const bool in_place = s->x == spot.x && s->y == spot.y;
		/* In its place (or stuck when the squad stopped): look where the squad looks, so all soldiers turn together. */
		if (in_place || (!s->moving && this->state == SquadState::Idle)) s->direction = at_way ? RtsVectorToDirection(way_place.x - s->x, way_place.y - s->y) : this->facing;

		if (RtsRideSoldierTick(this, s)) continue;

		RtsSoldierCombatTick(this, s);

		/* Dig when in place and nobody to shoot at. */
		s->digging = false;
		auto dig = [s]() {
			s->digging = true;
			s->anim++;
			if ((TimerGameTick::counter + s->index.base()) % RTS_DIG_DUST_INTERVAL == 0) {
				const Point f = RtsDirectionVector(s->direction);
				RtsAddImpact(RtsEffectType::Dust, s->x + f.x * RTS_SUBPIXELS * 2 / 256, s->y + f.y * RTS_SUBPIXELS * 2 / 256, 0);
			}
		};
		if (site != nullptr && !s->moving && !RtsSoldierHasEnemyTarget(this, s) && site->NeedsWork() &&
				site->GetDistanceSquared(s->x, s->y) <= static_cast<int64_t>(RTS_BUILDING_REACH) * RTS_BUILDING_REACH) {
			site->AddWork();
			dig();
		}
		if (at_way && !s->moving && !RtsSoldierHasEnemyTarget(this, s) && RtsDistanceSquared(s->x, s->y, way_place.x, way_place.y) <= static_cast<int64_t>(RTS_WAY_REACH) * RTS_WAY_REACH) {
			this->WayWork();
			dig();
		}
		if (digging && in_place && !RtsSoldierHasEnemyTarget(this, s)) {
			RtsAddTrenchWork(s->GetTile(), this->IsEngineers() ? RTS_ENGINEER_DIG_SPEED : 1, this->dig_facing);
			dig();
		}

		s->UpdateDrawCache();
	}

	/* The charge is ready: light the fuse and get away. */
	if (at_way && !this->way_repair && this->way_work >= RtsGetDemolitionWork(this->way)) this->LightFuse(way_place);
}

/**
 * Create a squad of soldiers. There must be room in the pools.
 * @param owner The owner.
 * @param tile Where it stands, walkable.
 * @param weapon The weapon of the soldiers.
 * @param soldiers Number of soldiers.
 * @return The squad.
 */
Squad *RtsCreateSquad(Owner owner, TileIndex tile, RtsWeapon weapon, uint8_t soldiers)
{
	const int32_t cx = TileX(tile) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2;
	const int32_t cy = TileY(tile) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2;
	Squad *sq = Squad::Create(owner, weapon, cx, cy);
	sq->full_size = soldiers;
	const RtsWeaponInfo &wi = RtsGetWeaponInfo(weapon);

	/* Reserve the slots first: the formation depends on the size of the squad. */
	sq->soldiers.resize(soldiers, SoldierID::Invalid());
	for (uint8_t slot = 0; slot < soldiers; slot++) {
		Point spot = sq->GetWalkableFormationSpot(slot);
		Soldier *s = Soldier::Create(sq->index, slot, spot.x, spot.y);
		s->direction = sq->facing;
		/* Not everybody ready to shoot at the same moment. */
		s->cooldown = static_cast<uint16_t>(RandomRange(wi.reload));
		sq->soldiers[slot] = s->index;
		s->UpdateDrawCache();
	}
	return sq;
}

/**
 * Create a vehicle. There must be room in the pools.
 * @param owner The owner.
 * @param tile Where it stands, walkable.
 * @param type The kind of vehicle.
 * @return Its squad.
 */
Squad *RtsCreateVehicle(Owner owner, TileIndex tile, RtsUnitType type)
{
	const int32_t cx = TileX(tile) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2;
	const int32_t cy = TileY(tile) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2;
	Squad *sq = Squad::Create(owner, RtsGetVehicleInfo(type).weapon, cx, cy);
	sq->type = type;
	sq->full_size = 1;
	Soldier *v = Soldier::Create(sq->index, 0, cx, cy);
	v->type = type;
	v->hp = RtsUnitMaxHp(type);
	v->direction = sq->facing;
	v->turret = sq->facing;
	sq->soldiers.push_back(v->index);
	v->UpdateDrawCache();
	return sq;
}

/**
 * A new soldier joins a squad of infantry. There must be room in the pool.
 * @param sq The squad.
 * @param x X where he appears, in RTS units.
 * @param y Y where he appears, in RTS units.
 * @return The soldier.
 */
Soldier *RtsAddSoldier(Squad *sq, int32_t x, int32_t y)
{
	Soldier *s = Soldier::Create(sq->index, static_cast<uint8_t>(sq->soldiers.size()), x, y);
	s->direction = sq->facing;
	s->cooldown = static_cast<uint16_t>(RandomRange(RtsGetWeaponInfo(sq->weapon).reload));
	s->in_bunker = sq->IsInBunker();
	sq->soldiers.push_back(s->index);
	sq->need_posts = true;
	s->UpdateDrawCache();
	return s;
}

/** Redraw all soldiers of the squad. */
void Squad::MarkDirty() const
{
	for (SoldierID id : this->soldiers) {
		Soldier::Get(id)->MarkDirty();
	}
}

/* ---------------------------------------------------------------------------------------------- */
/* Game loop hooks                                                                                  */
/* ---------------------------------------------------------------------------------------------- */

/** Run one game tick of all RTS units. Called from StateGameLoop() on every client. */
void RtsGameTick()
{
	_rts_path_budget = RTS_PATHS_PER_TICK;
	_rts_path_work_start = RtsGetPathWork();
	_rts_post_budget = RTS_POSTS_PER_TICK;
	RtsCollectMovingVehicles();
	RtsCollectTrains();
	for (Squad *sq : Squad::Iterate()) {
		sq->Tick();
	}
	RtsVehiclesMeetPeople();
	RtsTrainsRamVehicles();
	RtsShellTick();
	RtsWayTick();
	RtsBuildingTick();
	RtsRemoveDeadSoldiers();
	RtsTownTick();
	RtsWreckTick();
	RtsCivilianTick();
	if (TimerGameTick::counter % Ticks::DAY_TICKS == 0) {
		RtsCombatDailyLoop();
		RtsTrenchDailyLoop();
		RtsWayDailyLoop();
		RtsRideDailyLoop();
	}
	RtsEffectsTick();
	RtsSoundTick();
}

/**
 * Checksum of the simulation state of all RTS units.
 * It is mixed into the network sync check, so a client whose units went out of sync
 * gets a desync error instead of silently seeing a different game.
 * @return The checksum, 0 when there are no units.
 */
uint32_t RtsSyncChecksum()
{
	if (Squad::GetNumItems() == 0 && Civilian::GetNumItems() == 0 && _rts_house_damage.empty() && _rts_trenches.empty() && _rts_wrecks.empty() &&
			RtsBuilding::GetNumItems() == 0 && _rts_towns.empty() && _rts_ways.empty() && _rts_charges.empty() && _rts_shells.empty()) return 0;

	uint32_t hash = 2166136261U; // FNV-1a
	auto mix = [&hash](uint32_t v) {
		for (int i = 0; i < 4; i++) {
			hash ^= (v >> (i * 8)) & 0xFF;
			hash *= 16777619U;
		}
	};

	for (const Squad *sq : Squad::Iterate()) {
		mix(sq->index.base());
		mix(sq->owner.base());
		mix(to_underlying(sq->state));
		mix(to_underlying(sq->facing));
		mix(static_cast<uint32_t>(sq->x));
		mix(static_cast<uint32_t>(sq->y));
		mix(sq->dest.base());
		mix(sq->path_pos);
		mix(static_cast<uint32_t>(sq->path.size()));
		mix(static_cast<uint32_t>(sq->seg_x));
		mix(static_cast<uint32_t>(sq->seg_y));
		mix(static_cast<uint32_t>(sq->seg_done));
		mix(static_cast<uint32_t>(sq->soldiers.size()));
		mix(to_underlying(sq->weapon));
		mix(sq->target.base());
		mix(sq->enemy.base());
		mix(sq->fire_civ.base());
		mix(sq->fire_tile.base());
		mix(sq->need_posts);
		mix(static_cast<uint32_t>(sq->dig_tiles.size()));
		for (TileIndex tile : sq->dig_tiles) mix(tile.base());
		mix(to_underlying(sq->dig_facing));
		mix(to_underlying(sq->type));
		mix(sq->carrier.base());
		mix(sq->board.base());
		mix(sq->board_wait);
		mix(sq->full_size);
		mix(sq->town.base());
		mix(sq->bunker.base());
		mix(sq->enter.base());
		mix(sq->work.base());
		mix(sq->way.base());
		mix(sq->way_repair);
		mix(sq->way_work);
		mix(to_underlying(sq->ride_state));
		if (sq->ride_state != RtsRideState::None) {
			mix(sq->ride_goal.base());
			mix(sq->ride_from.base());
			mix(sq->ride_to.base());
			mix(to_underlying(sq->ride_type));
			mix(sq->ride_vehicle.base());
			mix(sq->ride_wait);
			mix(sq->ride_limit);
			mix(sq->ride_leave);
		}
		mix(sq->seek_ride);
		mix(sq->rides);
		if (sq->type == RtsUnitType::Train) {
			for (uint8_t dir : sq->path_dirs) mix(dir);
			mix(sq->last_leg);
			mix(sq->train_legs);
			mix(sq->stalled);
		}
	}
	for (const Soldier *s : Soldier::Iterate()) {
		mix(s->index.base());
		mix(s->squad.base());
		mix(s->slot);
		mix(to_underlying(s->direction));
		mix(static_cast<uint32_t>(s->x));
		mix(static_cast<uint32_t>(s->y));
		mix(s->hp);
		mix(s->burst_left);
		mix(s->cooldown);
		mix(s->target.base());
		mix(s->has_post);
		mix(static_cast<uint32_t>(s->post_x));
		mix(static_cast<uint32_t>(s->post_y));
		mix(to_underlying(s->turret));
		mix(s->turn_wait);
		mix(s->turret_wait);
		mix(s->second_burst);
		mix(s->second_cooldown);
		mix(s->deploy);
		mix(s->seat.base());
		mix(s->seated);
		mix(s->car.base());
		mix(to_underlying(s->type));
	}
	hash = RtsShellChecksum(RtsWayChecksum(RtsRideChecksum(hash)));
	return RtsTownChecksum(RtsBuildingChecksum(RtsCivilianChecksum(RtsWreckChecksum(RtsTrenchChecksum(RtsCombatChecksum(hash))))));
}

/**
 * A company is removed or bought: its units are removed or change owner.
 * @param old_owner The company that goes away.
 * @param new_owner The company that takes over, or INVALID_OWNER to remove the units.
 */
void RtsChangeOwnership(CompanyID old_owner, CompanyID new_owner)
{
	for (Squad *sq : Squad::Iterate()) {
		if (sq->owner != old_owner) continue;
		if (new_owner == INVALID_OWNER) {
			RtsOnSquadOrderChanged(sq);
			delete sq;
		} else {
			sq->owner = new_owner;
			sq->MarkDirty();
		}
	}
	RtsTownsChangeOwnership(old_owner, new_owner);
	RtsWaysChangeOwnership(old_owner, new_owner);
	RtsShellsChangeOwnership(old_owner, new_owner);
}

/** Rebuild the caches of the units after loading a game (or joining a network game). */
void RtsAfterLoad()
{
	extern uint16_t _rts_savegame_version;

	/* Remove units that refer to things that do not exist (damaged savegame). */
	for (Squad *sq : Squad::Iterate()) {
		if (!Company::IsValidID(sq->owner) && sq->owner != RTS_HOSTILE_OWNER && sq->owner != RTS_MILITIA_OWNER) delete sq;
	}
	for (Soldier *s : Soldier::Iterate()) {
		if (!Squad::IsValidID(s->squad)) delete s;
	}
	for (Squad *sq : Squad::Iterate()) {
		std::erase_if(sq->soldiers, [sq](SoldierID id) { return !Soldier::IsValidID(id) || Soldier::Get(id)->squad != sq->index; });
		if (sq->soldiers.empty()) {
			delete sq;
			continue;
		}
		if (sq->path_pos > sq->path.size()) sq->path_pos = static_cast<uint16_t>(sq->path.size());
		if (sq->type >= RtsUnitType::End) sq->type = RtsUnitType::Infantry;
		if (sq->weapon >= RtsWeapon::End) sq->weapon = RtsWeapon::Rifle;
		/* Vehicles always have the weapon of their kind; its number changed when engineers were added in version 7. */
		if (RtsIsTrainCar(sq->type)) sq->type = RtsUnitType::Train;
		if (sq->IsVehicle()) sq->weapon = RtsGetVehicleInfo(sq->type).weapon;
		sq->full_size = std::max(sq->full_size, static_cast<uint8_t>(sq->soldiers.size()));
		for (SoldierID id : sq->soldiers) {
			Soldier *s = Soldier::Get(id);
			if (sq->type != RtsUnitType::Train || !RtsIsTrainCar(s->type)) s->type = sq->type;
		}
		if (!IsValidDirection(sq->dig_facing)) sq->dig_facing = Direction::NE;
		std::erase_if(sq->dig_tiles, [](TileIndex tile) { return tile >= Map::Size(); });
	}
	RtsWaysAfterLoad();
	RtsShellsAfterLoad();
	RtsBuildingAfterLoad();
	RtsTownAfterLoad();
	for (Squad *sq : Squad::Iterate()) {
		if (!RtsBuilding::IsValidID(sq->bunker)) sq->bunker = RtsBuildingID::Invalid();
		if (!RtsBuilding::IsValidID(sq->enter)) sq->enter = RtsBuildingID::Invalid();
		if (!RtsBuilding::IsValidID(sq->work)) sq->work = RtsBuildingID::Invalid();
		for (SoldierID id : sq->soldiers) Soldier::Get(id)->in_bunker = sq->IsInBunker();
		if (!Squad::IsValidID(sq->target)) sq->target = SquadID::Invalid();
		if (!Squad::IsValidID(sq->enemy)) sq->enemy = SquadID::Invalid();
		if (!Squad::IsValidID(sq->board)) sq->board = SquadID::Invalid();
		if (!Squad::IsValidID(sq->carrier)) sq->carrier = SquadID::Invalid();
		for (SoldierID id : sq->soldiers) Soldier::Get(id)->aboard = sq->IsAboard();
	}
	RtsTrainsAfterLoad();
	RtsRideAfterLoad();
	for (Soldier *s : Soldier::Iterate()) {
		if (!IsValidDirection(s->turret)) s->turret = s->direction;
		if (!Soldier::IsValidID(s->target)) s->target = SoldierID::Invalid();
	}
	RtsCivilianAfterLoad();
	RtsClearEffects();
	RtsClearSounds();

	for (Soldier *s : Soldier::Iterate()) {
		s->coord = {INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN};
		if (!s->aboard) s->UpdateDrawCache();
	}

	/* Conversions of older RTS savegame data. */
	if (_rts_savegame_version < 2) {
		/* Version 1 had no straight pieces: continue from where the squad stands. */
		for (Squad *sq : Squad::Iterate()) {
			sq->seg_x = sq->x;
			sq->seg_y = sq->y;
			sq->seg_done = 0;
		}
	}
	if (_rts_savegame_version < 4) {
		/* Version 3 had no posts: standing squads look for cover right after loading. */
		for (Squad *sq : Squad::Iterate()) sq->need_posts = true;
	}

	/* Reset the version, so a following load of a savegame without RTS data sees 0. */
	_rts_savegame_version = 0;
}
