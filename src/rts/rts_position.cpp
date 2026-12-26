/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_position.cpp Soldiers of a standing squad choose good places ("posts") by themselves.
 *
 * When a squad stands, every soldier gets a post near the squad's centre:
 *  - first of all a place from which he can shoot at the enemy (in range, nothing in the
 *    way, no friend in the line of fire), so the whole squad fights;
 *  - then the best cover against the enemy: a trench, a building, trees;
 *  - then a place close to where he is, so soldiers do not run around.
 * Without an enemy, soldiers take cover against the direction the squad looks.
 * Soldiers stay within #RTS_POST_LEASH of the squad's centre, so the player keeps control.
 *
 * Places tried: the formation spots, places along the edges of tiles next to buildings and
 * trees (near the corners a soldier can lean out and shoot), places in trenches and among
 * trees, and, when there is an enemy, a grid of places in the open.
 *
 * This runs in the game loop on every client: integer maths only, and squads, soldiers
 * and places are always processed in the same order.
 */

#include "../stdafx.h"
#include "../core/bitmath_func.hpp"
#include "../map_func.h"
#include "../tile_map.h"
#include "rts_combat.h"
#include "rts_cover.h"
#include "rts_pathfind.h"
#include "rts_ride.h"
#include "rts_unit.h"
#include "rts_vehicle.h"

#include "../safeguards.h"

/** Soldiers keep this close to the centre of their squad when they choose posts (RTS units, 2 tiles). */
static constexpr int RTS_POST_LEASH = 2 * RTS_TILE_UNITS;
/** Smallest distance between the posts of two soldiers (RTS units, 4 world pixels). */
static constexpr int RTS_POST_SPACING = 64;
/** Distance of places next to a building or trees from the border of the tile (RTS units, 2.5 world pixels). */
static constexpr int RTS_POST_HUG_DEPTH = 40;
/** Distance of the corner places from the corner of a tile, along its border (RTS units, 2.5 world pixels). */
static constexpr int RTS_POST_CORNER = 40;
/** Distance between the places in the open, tried when there is an enemy (RTS units, 8 world pixels). */
static constexpr int RTS_POST_OPEN_STEP = 128;
/** Free room between a post and a vehicle or wreck (RTS units, 2 world pixels). */
static constexpr int RTS_POST_VEHICLE_ROOM = 32;
/** Number of enemy soldiers tried as targets from each place. */
static constexpr uint RTS_POST_TARGET_SAMPLES = 4;
/** Soldiers do not stand closer than this to the line of fire of a friend (RTS units), as in the shooting code. */
static constexpr int RTS_POST_FRIEND_CLEARANCE = 40;
/** Most places a soldier tries before he gives up and stays in the formation. */
static constexpr uint RTS_POST_MAX_TRIES = 8;

/* Scores of a place. Being able to shoot matters most, then cover, then a short walk. */
/** Score of a place from which the soldier can shoot at the enemy. */
static constexpr int RTS_SCORE_CAN_SHOOT = 1000;
/** Score per percent of the chance that the cover takes a bullet. */
static constexpr int RTS_SCORE_PER_COVER_PERCENT = 10;
/** Penalty of a place in the line of fire of a friend who was given his post before. */
static constexpr int RTS_SCORE_BLOCKS_FRIEND = 700;
/** Bonus of the soldier's own spot in the formation, so the formation stays when nothing is better. */
static constexpr int RTS_SCORE_OWN_SPOT = 20;
/** Bonus of the soldier's current post, so soldiers do not swap places for nothing. */
static constexpr int RTS_SCORE_KEEP_POST = 40;

/** A place a soldier may take. */
struct RtsPostPlace {
	int32_t x; ///< X in RTS units.
	int32_t y; ///< Y in RTS units.
	int score; ///< Score of the place itself: cover and closeness to the squad's centre.
	uint8_t los_known = 0; ///< Bit set per target sample: the line of fire was checked.
	uint8_t los_free = 0; ///< Bit set per target sample: nothing blocks the line of fire.
};

/** A post given to a soldier. */
struct RtsGivenPost {
	int32_t x; ///< X in RTS units.
	int32_t y; ///< Y in RTS units.
	int target; ///< Index of the target sample he can shoot at from there, or -1.
};

/**
 * Is a point within the clearance of the line between two other points (and between them)?
 * @param px X of the point.
 * @param py Y of the point.
 * @param x1 X of the start of the line.
 * @param y1 Y of the start of the line.
 * @param x2 X of the end of the line.
 * @param y2 Y of the end of the line.
 * @return \c true if the point stands in the line.
 */
static bool RtsIsInLine(int32_t px, int32_t py, int32_t x1, int32_t y1, int32_t x2, int32_t y2)
{
	const int64_t dx = static_cast<int64_t>(x2) - x1;
	const int64_t dy = static_cast<int64_t>(y2) - y1;
	const int64_t len2 = dx * dx + dy * dy;
	if (len2 == 0) return false;
	const int64_t qx = static_cast<int64_t>(px) - x1;
	const int64_t qy = static_cast<int64_t>(py) - y1;
	const int64_t along = qx * dx + qy * dy;
	if (along <= 0 || along >= len2) return false;
	const int64_t cross = std::abs(qx * dy - qy * dx);
	const int64_t len = static_cast<int64_t>(RtsIntSqrt(static_cast<uint64_t>(len2)));
	return cross < RTS_POST_FRIEND_CLEARANCE * len;
}

/**
 * Choose a post for every soldier of the standing squad. See the file comment.
 */
void Squad::ChoosePosts()
{
	this->need_posts = false;
	if (this->soldiers.empty()) return;

	const RtsWeaponInfo &wi = RtsGetWeaponInfo(this->weapon);
	const int64_t range2 = static_cast<int64_t>(wi.range) * wi.range;
	const int64_t leash2 = static_cast<int64_t>(RTS_POST_LEASH) * RTS_POST_LEASH;

	/* Who to shoot at: a few soldiers spread over the enemy squad. */
	const Squad *enemy = Squad::GetIfValid(this->enemy);
	if (enemy != nullptr && !RtsAreEnemies(this->owner, enemy->owner)) enemy = nullptr;
	const Soldier *targets[RTS_POST_TARGET_SAMPLES];
	uint num_targets = 0;
	if (enemy != nullptr) {
		const uint n = static_cast<uint>(enemy->soldiers.size());
		for (uint i = 0; i < RTS_POST_TARGET_SAMPLES && i < n; i++) {
			const Soldier *e = Soldier::Get(enemy->soldiers[i * n / std::min(n, RTS_POST_TARGET_SAMPLES)]);
			if (RtsCanBeShotAt(e) && (!e->IsVehicle() || RtsCanHurtUnit(this, e->type))) targets[num_targets++] = e;
		}
	}

	int32_t threat_x;
	int32_t threat_y;
	this->GetThreatPoint(threat_x, threat_y);

	/* Vehicles standing around take up room. */
	static std::vector<const Soldier *> vehicles;
	vehicles.clear();
	for (const Squad *sq : Squad::Iterate()) {
		if (!sq->IsVehicle() || sq->type == RtsUnitType::Train || sq->soldiers.empty()) continue; // Nobody takes a post on the tracks of a train anyway.
		if (RtsDistanceSquared(this->x, this->y, sq->x, sq->y) < static_cast<int64_t>(RTS_POST_LEASH + RTS_TILE_UNITS) * (RTS_POST_LEASH + RTS_TILE_UNITS)) vehicles.push_back(Soldier::Get(sq->soldiers.front()));
	}

	/* Collect the places. */
	static std::vector<RtsPostPlace> places;
	places.clear();
	auto add = [&](int32_t x, int32_t y) {
		if (RtsDistanceSquared(this->x, this->y, x, y) > leash2) return;
		if (!RtsIsTileWalkable(RtsTileAt(x, y))) return;
		for (const Soldier *v : vehicles) {
			const int64_t room = RtsGetVehicleInfo(v->type).radius + RTS_POST_VEHICLE_ROOM;
			if (RtsDistanceSquared(x, y, v->x, v->y) < room * room) return;
		}
		const RtsCoverInfo ci = RtsGetCover(x, y, threat_x, threat_y);
		const int64_t from_centre = RtsIntSqrt(static_cast<uint64_t>(RtsDistanceSquared(this->x, this->y, x, y)));
		const int score = static_cast<int>(RtsCoverMissChance(ci.cover)) * RTS_SCORE_PER_COVER_PERCENT - static_cast<int>(from_centre / (2 * RTS_SUBPIXELS));
		places.push_back({ x, y, score });
	};

	/* The formation spots come first: the fallback when nothing better is around. */
	const uint formation_places = static_cast<uint>(this->soldiers.size());
	for (uint slot = 0; slot < formation_places; slot++) {
		Point spot = this->GetWalkableFormationSpot(slot);
		size_t before = places.size();
		add(spot.x, spot.y);
		if (places.size() == before) places.push_back({ spot.x, spot.y, 0 }); // Always keep it, also beyond the leash.
	}

	/* Around the wrecks of vehicles. */
	for (const RtsWreck &w : _rts_wrecks) {
		if (RtsDistanceSquared(this->x, this->y, w.x, w.y) > 2 * leash2) continue;
		const int distance = RtsGetVehicleInfo(w.type).radius + RTS_POST_VEHICLE_ROOM;
		for (Direction dir = Direction::Begin; dir < Direction::End; dir = static_cast<Direction>(to_underlying(dir) + 1)) {
			const Point d = RtsDirectionVector(dir);
			add(w.x + d.x * distance / 256, w.y + d.y * distance / 256);
		}
	}

	const int ctx = this->x / RTS_TILE_UNITS;
	const int cty = this->y / RTS_TILE_UNITS;
	const int reach = RTS_POST_LEASH / RTS_TILE_UNITS;
	for (int ty = cty - reach; ty <= cty + reach; ty++) {
		for (int tx = ctx - reach; tx <= ctx + reach; tx++) {
			if (tx < 0 || ty < 0 || tx > static_cast<int>(Map::MaxX()) || ty > static_cast<int>(Map::MaxY())) continue;
			const TileIndex tile = TileXY(tx, ty);
			if (!RtsIsTileWalkable(tile)) continue;
			const int32_t bx = tx * RTS_TILE_UNITS;
			const int32_t by = ty * RTS_TILE_UNITS;

			if (RtsIsTrench(tile)) {
				for (uint i = 0; i < RTS_TRENCH_SPOTS; i++) {
					Point p = RtsTrenchSpot(tile, i);
					add(p.x, p.y);
				}
				continue;
			}

			if (IsTileType(tile, TileType::Trees)) {
				/* Among the trees. */
				for (int gy = 0; gy < 3; gy++) {
					for (int gx = 0; gx < 3; gx++) add(bx + 48 + gx * 80, by + 48 + gy * 80);
				}
			} else if (enemy != nullptr) {
				/* In the open, to find a line of fire. */
				for (int gy = RTS_POST_OPEN_STEP / 2; gy < RTS_TILE_UNITS; gy += RTS_POST_OPEN_STEP) {
					for (int gx = RTS_POST_OPEN_STEP / 2; gx < RTS_TILE_UNITS; gx += RTS_POST_OPEN_STEP) add(bx + gx, by + gy);
				}
			}

			/* Along the borders with buildings and trees. */
			auto is_cover = [](int nx, int ny) {
				if (nx < 0 || ny < 0 || nx > static_cast<int>(Map::MaxX()) || ny > static_cast<int>(Map::MaxY())) return false;
				return RtsGetTileCover(TileXY(nx, ny)) != RtsTileCover::Open;
			};
			const int lo = RTS_POST_HUG_DEPTH;
			const int hi = RTS_TILE_UNITS - RTS_POST_HUG_DEPTH;
			const int along[3] = { RTS_POST_CORNER, RTS_TILE_UNITS / 2, RTS_TILE_UNITS - RTS_POST_CORNER };
			const bool west = is_cover(tx - 1, ty);
			const bool east = is_cover(tx + 1, ty);
			const bool north = is_cover(tx, ty - 1);
			const bool south = is_cover(tx, ty + 1);
			for (int a : along) {
				if (west) add(bx + lo, by + a);
				if (east) add(bx + hi, by + a);
				if (north) add(bx + a, by + lo);
				if (south) add(bx + a, by + hi);
			}
			/* Corners next to a building or trees only diagonally. */
			if (!west && !north && is_cover(tx - 1, ty - 1)) add(bx + lo, by + lo);
			if (!east && !north && is_cover(tx + 1, ty - 1)) add(bx + hi, by + lo);
			if (!west && !south && is_cover(tx - 1, ty + 1)) add(bx + lo, by + hi);
			if (!east && !south && is_cover(tx + 1, ty + 1)) add(bx + hi, by + hi);
		}
	}

	/* Can a soldier at a place shoot at one of the targets? Lines of fire are checked once per place and target. */
	static std::vector<RtsGivenPost> given;
	given.clear();
	auto shoot_target = [&](RtsPostPlace &p) -> int {
		for (uint k = 0; k < num_targets; k++) {
			const Soldier *e = targets[k];
			if (RtsDistanceSquared(p.x, p.y, e->x, e->y) > range2) continue;
			if (!HasBit(p.los_known, k)) {
				SetBit(p.los_known, k);
				if (RtsHasLineOfFire(p.x, p.y, e->x, e->y)) SetBit(p.los_free, k);
			}
			if (!HasBit(p.los_free, k)) continue;
			bool blocked = false;
			for (const RtsGivenPost &g : given) {
				if (RtsIsInLine(g.x, g.y, p.x, p.y, e->x, e->y)) {
					blocked = true;
					break;
				}
			}
			if (!blocked) return static_cast<int>(k);
		}
		return -1;
	};

	/* Give the soldiers their posts, one after another. */
	static std::vector<bool> rejected;
	for (SoldierID id : this->soldiers) {
		Soldier *s = Soldier::Get(id);
		if (!s->IsAlive()) continue;

		rejected.assign(places.size(), false);
		bool found = false;
		for (uint attempt = 0; attempt < RTS_POST_MAX_TRIES && !found; attempt++) {
			int best_score = INT_MIN;
			int best_target = -1;
			size_t best = places.size();
			for (size_t i = 0; i < places.size(); i++) {
				if (rejected[i]) continue;
				RtsPostPlace &p = places[i];

				/* Not on top of a friend. */
				bool taken = false;
				for (const RtsGivenPost &g : given) {
					if (RtsDistanceSquared(g.x, g.y, p.x, p.y) < static_cast<int64_t>(RTS_POST_SPACING) * RTS_POST_SPACING) {
						taken = true;
						break;
					}
				}
				if (taken) continue;

				int score = p.score;
				score -= static_cast<int>(RtsIntSqrt(static_cast<uint64_t>(RtsDistanceSquared(s->x, s->y, p.x, p.y))) / RTS_SUBPIXELS);
				if (i == s->slot && i < formation_places) score += RTS_SCORE_OWN_SPOT;
				if (s->has_post && RtsDistanceSquared(s->post_x, s->post_y, p.x, p.y) < static_cast<int64_t>(2 * RTS_SUBPIXELS) * (2 * RTS_SUBPIXELS)) score += RTS_SCORE_KEEP_POST;
				for (const RtsGivenPost &g : given) {
					if (g.target >= 0 && RtsIsInLine(p.x, p.y, g.x, g.y, targets[g.target]->x, targets[g.target]->y)) {
						score -= RTS_SCORE_BLOCKS_FRIEND;
						break;
					}
				}

				/* Only check the lines of fire when the place could still win. */
				if (score + (num_targets > 0 ? RTS_SCORE_CAN_SHOOT : 0) <= best_score) continue;
				const int target = num_targets > 0 ? shoot_target(p) : -1;
				if (target >= 0) score += RTS_SCORE_CAN_SHOOT;
				if (score > best_score) {
					best_score = score;
					best_target = target;
					best = i;
				}
			}
			if (best == places.size()) break;

			/* Soldiers walk straight to their posts: it must not be behind a house. */
			const RtsPostPlace &p = places[best];
			if (!RtsIsStraightWalkable(s->x, s->y, p.x, p.y)) {
				rejected[best] = true;
				continue;
			}
			s->has_post = true;
			s->post_x = p.x;
			s->post_y = p.y;
			given.push_back({ p.x, p.y, best_target });
			found = true;
		}

		if (!found) {
			/* Nothing reachable: stay in the formation. */
			Point spot = this->GetWalkableFormationSpot(s->slot);
			s->has_post = true;
			s->post_x = spot.x;
			s->post_y = spot.y;
			given.push_back({ spot.x, spot.y, -1 });
		}
	}
}
