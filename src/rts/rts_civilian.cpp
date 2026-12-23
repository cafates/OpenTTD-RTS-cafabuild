/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_civilian.cpp Civilians: town people who walk the streets, panic in fights and can be killed.
 *
 * Life of a civilian:
 *  - every town keeps a number of civilians outside, in proportion to its population;
 *    they come out of a house of the town onto the street in front of it;
 *  - they stroll from tile to tile, preferring streets and staying in their town,
 *    and after a while walk into the next house and are gone;
 *  - gunfire nearby makes them panic: they run away from it and into the next house
 *    that is not towards the shooting, and stay there until it has been quiet for a while;
 *  - bullets hit them like soldiers; a dead civilian makes the town dislike the shooter's company,
 *    much more when he was shot on purpose (Shift + right click);
 *  - a house that collapses under gunfire kills the people hiding in it.
 *
 * All of this is part of the game state and runs on every client: integer maths, the
 * synchronised Random(), and civilians are processed in pool order.
 */

#include "../stdafx.h"
#include "../core/backup_type.hpp"
#include "../core/pool_func.hpp"
#include "../core/random_func.hpp"
#include "../command_type.h"
#include "../debug.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../house.h"
#include "../map_func.h"
#include "../sprite.h"
#include "../tile_map.h"
#include "../town.h"
#include "../town_map.h"
#include "../viewport_func.h"
#include "../zoom_func.h"
#include "../timer/timer_game_tick.h"
#include "rts_civilian.h"
#include "rts_effects.h"
#include "rts_gui.h"
#include "rts_pathfind.h"
#include "rts_unit.h"

#include "../safeguards.h"

/** Size of a world pixel in viewport coordinates, as a signed number. */
static constexpr int RTS_ZB = static_cast<int>(ZOOM_BASE);

CivilianPool _civilian_pool("Civilian");
INSTANTIATE_POOL_METHODS(Civilian)

/** A town keeps one civilian outside for this many inhabitants. */
static constexpr uint RTS_CIV_POPULATION_PER_CIVILIAN = 40;
/** Most civilians outside per town. */
static constexpr uint RTS_CIV_MAX_PER_TOWN = 30;
/** Each town lets a civilian out at most this often (in ticks). */
static constexpr uint RTS_CIV_SPAWN_INTERVAL = 32;
/** Nobody comes out of a house when a fight is this close (in tiles). */
static constexpr uint RTS_CIV_SPAWN_SAFE_DISTANCE = 10;
/** A stroll lasts at least this many ticks (about 25 seconds)... */
static constexpr uint RTS_CIV_STROLL_TICKS = 900;
/** ... plus up to this many at random. */
static constexpr uint RTS_CIV_STROLL_RANDOM = 1800;
/** A civilian going home who finds no house in this many ticks just disappears. */
static constexpr uint16_t RTS_CIV_GO_HOME_TIMEOUT = 1500;
/** A civilian panics for this many ticks (about 10 seconds) after the last shot he heard. */
static constexpr uint16_t RTS_CIV_PANIC_TICKS = 370;
/** A civilian stays in his hiding place for at least this many ticks (about 15 seconds) after the last shot he heard... */
static constexpr uint16_t RTS_CIV_HIDE_TICKS = 560;
/** ... plus up to this many at random, so they do not all come out at once. */
static constexpr uint RTS_CIV_HIDE_RANDOM = 370;
/** Civilians hear a shot this far from the shooter (RTS units). */
static constexpr int64_t RTS_CIV_HEAR_DISTANCE = 7 * RTS_TILE_UNITS;
/** Civilians are scared by a bullet hitting this close to them (RTS units). */
static constexpr int64_t RTS_CIV_IMPACT_DISTANCE = 3 * RTS_TILE_UNITS;
/** Doors: how far into the tile of the house civilians walk before they are inside (RTS units). */
static constexpr int32_t RTS_CIV_DOOR_DEPTH = 40;
/** Change of the town rating for a civilian killed by accident (crossfire, stray bullet, collapsing house). */
static constexpr int RTS_CIV_RATING_ACCIDENT = -50;
/** Change of the town rating for a civilian killed on purpose. */
static constexpr int RTS_CIV_RATING_DELIBERATE = -150;

/**
 * Colours of the clothes of civilians: quiet colours, so they are not taken for soldiers.
 * Indexed by bits 1-3 of Civilian::look.
 */
static const Colours _rts_civilian_colours[] = {
	Colours::Cream, Colours::Brown, Colours::Grey, Colours::White,
	Colours::Mauve, Colours::PaleGreen, Colours::LightBlue, Colours::Pink,
};

/**
 * Palette for the clothes of a civilian.
 * @param look The look of the civilian.
 * @return The palette.
 */
PaletteID RtsGetCivilianPalette(uint8_t look)
{
	return GetColourPalette(_rts_civilian_colours[(look >> 1) & 7]);
}

/**
 * Which body of the sprites a civilian has. There are two for men and two for women; the colour of
 * the clothes decides which one, so every civilian keeps theirs.
 * @param look The look of the civilian.
 * @return Number of the body, below RTS_CIVILIAN_BODIES.
 */
uint RtsGetCivilianBody(uint8_t look)
{
	return (look & 1) + (((look >> 1) ^ (look >> 2) ^ (look >> 3)) & 1) * 2;
}

/**
 * Centre of a tile in RTS units.
 * @param tile The tile.
 * @return The centre.
 */
static Point RtsTileCentre(TileIndex tile)
{
	return { static_cast<int32_t>(TileX(tile)) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2, static_cast<int32_t>(TileY(tile)) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2 };
}

/**
 * The neighbouring tile in a direction, if it exists.
 * @param tile The tile.
 * @param dx Step along X (-1, 0 or 1).
 * @param dy Step along Y (-1, 0 or 1).
 * @return The neighbour, or INVALID_TILE at the edge of the map.
 */
static TileIndex RtsNeighbour(TileIndex tile, int dx, int dy)
{
	int x = static_cast<int>(TileX(tile)) + dx;
	int y = static_cast<int>(TileY(tile)) + dy;
	if (x < 0 || y < 0 || x > static_cast<int>(Map::MaxX()) || y > static_cast<int>(Map::MaxY())) return INVALID_TILE;
	return TileXY(x, y);
}

/** Steps to the four neighbours that share an edge with a tile. */
static const std::array<std::pair<int, int>, 4> _rts_straight_steps = {{ {1, 0}, {0, 1}, {-1, 0}, {0, -1} }};
/** Steps to all eight neighbours of a tile: first the straight ones, then the diagonal ones. */
static const std::array<std::pair<int, int>, 8> _rts_all_steps = {{ {1, 0}, {0, 1}, {-1, 0}, {0, -1}, {1, 1}, {-1, 1}, {-1, -1}, {1, -1} }};

/**
 * Is there a fight near a tile, so civilians should stay inside?
 * @param tile The tile.
 * @return \c true if a squad fights or shoots near the tile.
 */
static bool RtsIsFightNear(TileIndex tile)
{
	for (const Squad *sq : Squad::Iterate()) {
		if (!Squad::IsValidID(sq->enemy) && sq->fire_civ == CivilianID::Invalid() && sq->fire_tile == INVALID_TILE) continue;
		if (DistanceMax(sq->GetTile(), tile) <= RTS_CIV_SPAWN_SAFE_DISTANCE) return true;
	}
	return false;
}

/* ---------------------------------------------------------------------------------------------- */
/* Civilian                                                                                         */
/* ---------------------------------------------------------------------------------------------- */

Civilian::~Civilian()
{
	if (CleaningPool()) return;
	this->MarkDirty();

	/* Nobody shoots at this civilian any more. */
	for (Squad *sq : Squad::Iterate()) {
		if (sq->fire_civ != this->index) continue;
		RtsOnSquadOrderChanged(sq);
		sq->fire_civ = CivilianID::Invalid();
	}
}

/** @return The tile the civilian stands on. */
TileIndex Civilian::GetTile() const
{
	return RtsTileAt(this->x, this->y);
}

/** @return How far the civilian walks in this tick, in RTS units. Strolling is slow, fleeing fast. */
int Civilian::GetSpeed() const
{
	const int walk = RtsWalkSpeed(this->GetTile());
	if (this->state == CivilianState::Fleeing) return walk * 3 / 2;
	return std::max(2, walk / 2);
}

/**
 * Start walking to a neighbouring tile. On streets the civilian keeps to his side of the
 * street; elsewhere he walks to a random point of the tile.
 * @param tile The tile, a neighbour of the current one.
 */
void Civilian::WalkTo(TileIndex tile)
{
	const TileIndex cur = this->GetTile();
	const Point c = RtsTileCentre(tile);
	const int dx = static_cast<int>(TileX(tile)) - static_cast<int>(TileX(cur));
	const int dy = static_cast<int>(TileY(tile)) - static_cast<int>(TileY(cur));

	if (IsTileType(tile, TileType::Road) && (dx == 0) != (dy == 0)) {
		/* Keep to the right of the walking direction, a little wobbly. */
		const int side = this->lane * RTS_SUBPIXELS;
		const int along = static_cast<int>(RandomRange(65)) - 32;
		this->tx = c.x - dy * side + dx * along;
		this->ty = c.y + dx * side + dy * along;
	} else {
		this->tx = c.x + static_cast<int>(RandomRange(161)) - 80;
		this->ty = c.y + static_cast<int>(RandomRange(161)) - 80;
	}
	this->from = cur;
}

/** Choose the next tile to walk to: a stroll along the streets, or away from the danger when fleeing. */
void Civilian::ChooseNextTile()
{
	const TileIndex cur = this->GetTile();
	const bool flee = this->state == CivilianState::Fleeing;
	const Town *t = Town::GetIfValid(this->town);
	const uint town_r2 = t == nullptr ? 0 : t->cache.squared_town_zone_radius[to_underlying(HouseZone::TownEdge)] + 4;
	const uint cur_town_d2 = t == nullptr ? 0 : DistanceSquare(cur, t->xy);

	struct Choice {
		TileIndex tile;
		int64_t weight;
	};
	std::array<Choice, 8> choices{};
	uint n = 0;
	TileIndex back = INVALID_TILE;

	const bool on_road = IsTileType(cur, TileType::Road);
	const uint steps = flee ? 8 : 4;
	for (uint i = 0; i < steps; i++) {
		auto [dx, dy] = _rts_all_steps[i];
		TileIndex tile = RtsNeighbour(cur, dx, dy);
		if (tile == INVALID_TILE || !RtsIsTileWalkable(tile) || !RtsIsStepAllowed(cur, tile)) continue;
		if (dx != 0 && dy != 0) {
			/* Diagonally only when both tiles beside the way are free, so the straight line stays on walkable land. */
			TileIndex a = RtsNeighbour(cur, dx, 0);
			TileIndex b = RtsNeighbour(cur, 0, dy);
			if (a == INVALID_TILE || b == INVALID_TILE || !RtsIsTileWalkable(a) || !RtsIsTileWalkable(b)) continue;
		}
		if (tile == this->from) {
			back = tile;
			continue;
		}

		int64_t weight;
		if (flee) {
			/* As far from the danger as possible, with a little randomness so they scatter. */
			const Point c = RtsTileCentre(tile);
			weight = RtsDistanceSquared(c.x, c.y, this->danger_x, this->danger_y) / 64 + RandomRange(RTS_TILE_UNITS * RTS_TILE_UNITS / 256);
		} else {
			/* Streets are much more attractive than fields, more so when already on a street; do not leave the town. */
			weight = IsTileType(tile, TileType::Road) ? (on_road ? 24 : 8) : 1;
			if (t != nullptr) {
				uint d2 = DistanceSquare(tile, t->xy);
				if (d2 > town_r2 && d2 > cur_town_d2) weight = 0;
			}
		}
		if (weight > 0) choices[n++] = { tile, weight };
	}

	TileIndex next = INVALID_TILE;
	if (n > 0) {
		if (flee) {
			uint best = 0;
			for (uint i = 1; i < n; i++) {
				if (choices[i].weight > choices[best].weight) best = i;
			}
			next = choices[best].tile;
		} else {
			int64_t total = 0;
			for (uint i = 0; i < n; i++) total += choices[i].weight;
			int64_t pick = RandomRange(static_cast<uint32_t>(total));
			for (uint i = 0; i < n; i++) {
				pick -= choices[i].weight;
				if (pick < 0) {
					next = choices[i].tile;
					break;
				}
			}
		}
	} else if (back != INVALID_TILE) {
		/* A dead end: turn back. */
		next = back;
	}

	if (next == INVALID_TILE) {
		/* Nowhere to go: stand here; when strolling, go home soon. */
		this->tx = this->x;
		this->ty = this->y;
		if (this->state == CivilianState::Walking) this->timer = std::min<uint16_t>(this->timer, 1);
		return;
	}
	this->WalkTo(next);
}

/**
 * Look for a house next to the current tile and walk into it: to go home, or to hide from the shooting.
 * A fleeing civilian does not run into a house that lies towards the danger.
 * @return \c true if a house was found.
 */
bool Civilian::TryEnterHouse()
{
	const TileIndex cur = this->GetTile();
	if (!RtsIsTileWalkable(cur)) return false;

	const bool flee = this->state == CivilianState::Fleeing;
	const int64_t vx = this->danger_x - this->x;
	const int64_t vy = this->danger_y - this->y;
	const int64_t v2 = vx * vx + vy * vy;

	TileIndex best = INVALID_TILE;
	int64_t best_score = INT64_MIN;
	for (auto [dx, dy] : _rts_straight_steps) {
		TileIndex tile = RtsNeighbour(cur, dx, dy);
		if (tile == INVALID_TILE || !IsTileType(tile, TileType::House) || !IsHouseCompleted(tile)) continue;

		int64_t score;
		if (flee) {
			/* Not within 45 degrees of the direction of the danger. */
			const int64_t dot = dx * vx + dy * vy;
			if (dot > 0 && 2 * dot * dot > v2) continue;
			const Point c = RtsTileCentre(tile);
			score = RtsDistanceSquared(c.x, c.y, this->danger_x, this->danger_y);
		} else {
			/* Preferably a house of the own town. */
			score = GetTownIndex(tile) == this->town ? 1 : 0;
		}
		if (score > best_score) {
			best = tile;
			best_score = score;
		}
	}
	if (best == INVALID_TILE) return false;

	/* Walk to the "door": just across the edge between the two tiles. */
	const Point c = RtsTileCentre(cur);
	const int dx = static_cast<int>(TileX(best)) - static_cast<int>(TileX(cur));
	const int dy = static_cast<int>(TileY(best)) - static_cast<int>(TileY(cur));
	const int32_t depth = RTS_TILE_UNITS / 2 + RTS_CIV_DOOR_DEPTH;
	constexpr int32_t DOOR_WIDTH = RTS_TILE_UNITS / 4;
	if (dx != 0) {
		this->tx = c.x + dx * depth;
		this->ty = Clamp(this->y, c.y - DOOR_WIDTH, c.y + DOOR_WIDTH);
	} else {
		this->tx = Clamp(this->x, c.x - DOOR_WIDTH, c.x + DOOR_WIDTH);
		this->ty = c.y + dy * depth;
	}
	this->house = best;
	this->from = cur;
	return true;
}

/**
 * The civilian reached the point he walked to.
 * @return \c false if he went into his house and leaves the game.
 */
bool Civilian::OnArrived()
{
	if (this->house != INVALID_TILE) {
		if (!IsTileType(this->house, TileType::House)) {
			/* The house is gone. */
			this->house = INVALID_TILE;
			this->ChooseNextTile();
			return true;
		}
		if (this->state == CivilianState::Fleeing) {
			/* Inside: hide until it is quiet. */
			this->state = CivilianState::Hiding;
			this->timer = static_cast<uint16_t>(RTS_CIV_HIDE_TICKS + RandomRange(RTS_CIV_HIDE_RANDOM));
			this->moving = false;
			this->MarkDirty();
			this->coord = {INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN};
			return true;
		}
		/* Home. */
		return false;
	}

	if ((this->state == CivilianState::GoingHome || this->state == CivilianState::Fleeing) && this->TryEnterHouse()) return true;
	this->ChooseNextTile();
	return true;
}

/**
 * Hear gunfire: panic and run away from it, or stay longer in the hiding place.
 * @param from_x X of the gunfire in RTS units.
 * @param from_y Y of the gunfire in RTS units.
 */
void Civilian::Panic(int32_t from_x, int32_t from_y)
{
	if (this->state == CivilianState::Hiding) {
		this->timer = std::max(this->timer, RTS_CIV_HIDE_TICKS);
		return;
	}

	const bool was_fleeing = this->state == CivilianState::Fleeing;
	this->state = CivilianState::Fleeing;
	this->timer = RTS_CIV_PANIC_TICKS;
	this->danger_x = from_x;
	this->danger_y = from_y;

	/* React at once: into a house right here, or turn away from the danger. Already on the way into a house: keep going. */
	if (!was_fleeing && this->house == INVALID_TILE && !this->TryEnterHouse()) this->ChooseNextTile();
}

/** Come out of the hiding place onto the street, when it is quiet or the house is gone. */
void Civilian::ComeOut()
{
	const bool house_stands = IsTileType(this->house, TileType::House);
	TileIndex out = this->from;
	if (out == INVALID_TILE || !RtsIsTileWalkable(out)) {
		out = INVALID_TILE;
		for (auto [dx, dy] : _rts_straight_steps) {
			TileIndex tile = RtsNeighbour(this->house, dx, dy);
			if (tile != INVALID_TILE && RtsIsTileWalkable(tile)) {
				out = tile;
				break;
			}
		}
	}

	if (out == INVALID_TILE) {
		if (house_stands) {
			/* No way out: wait a bit longer. */
			this->timer = RTS_CIV_HIDE_TICKS;
			return;
		}
		/* The house is gone and something else is there: appear on the nearest free tile. */
		out = RtsNearestWalkableTile(this->house, 4);
		if (out == INVALID_TILE) return;
		const Point c = RtsTileCentre(out);
		this->x = c.x;
		this->y = c.y;
	}

	this->state = CivilianState::Walking;
	this->timer = static_cast<uint16_t>(RTS_CIV_STROLL_TICKS / 3 + RandomRange(RTS_CIV_STROLL_TICKS));
	const TileIndex left_house = this->house;
	this->house = INVALID_TILE;
	if (out != this->GetTile()) {
		this->WalkTo(out);
	} else {
		this->tx = this->x;
		this->ty = this->y;
	}
	this->from = left_house;
}

/** One tick inside a house: wait until it is quiet, or come out when the house is gone. */
void Civilian::TickHiding()
{
	if (!IsTileType(this->house, TileType::House)) {
		this->ComeOut();
		return;
	}
	if (this->timer > 0) {
		this->timer--;
		return;
	}
	this->ComeOut();
}

/**
 * Run one game tick of the civilian.
 * @return \c false if the civilian leaves the game (went home, or his town is gone).
 */
bool Civilian::Tick()
{
	if (!Town::IsValidID(this->town)) return false;

	if (this->state == CivilianState::Hiding) {
		this->TickHiding();
		if (this->state == CivilianState::Hiding) return true;
		this->UpdateDrawCache();
		return true;
	}

	if (this->timer > 0) this->timer--;
	if (this->timer == 0) {
		switch (this->state) {
			case CivilianState::Walking:
				this->state = CivilianState::GoingHome;
				this->timer = RTS_CIV_GO_HOME_TIMEOUT;
				break;

			case CivilianState::GoingHome:
				/* No house found for a long time (open land): just leave. */
				if (this->house == INVALID_TILE) return false;
				break;

			case CivilianState::Fleeing:
				/* Calmed down. On the way into a house: go in and stay there. */
				this->state = this->house == INVALID_TILE ? CivilianState::Walking : CivilianState::GoingHome;
				this->timer = static_cast<uint16_t>(RTS_CIV_STROLL_TICKS / 3 + RandomRange(RTS_CIV_STROLL_TICKS));
				break;

			default: break;
		}
	}

	/* Something was built where the civilian was going. */
	if (this->house == INVALID_TILE && (this->tx != this->x || this->ty != this->y) && !RtsIsTileWalkable(RtsTileAt(this->tx, this->ty))) {
		this->ChooseNextTile();
	}

	this->moving = false;
	const int64_t dx = this->tx - this->x;
	const int64_t dy = this->ty - this->y;
	if (dx == 0 && dy == 0) {
		if (!this->OnArrived()) return false;
	} else {
		const int speed = this->GetSpeed();
		const int64_t dist = std::max<int64_t>(1, RtsIntSqrt(static_cast<uint64_t>(dx * dx + dy * dy)));
		if (dist <= speed) {
			this->x = this->tx;
			this->y = this->ty;
		} else {
			this->x += static_cast<int32_t>(dx * speed / dist);
			this->y += static_cast<int32_t>(dy * speed / dist);
		}
		this->direction = RtsTurnTowards(this->direction, dx, dy);
		this->moving = true;
		this->anim++;
		if (this->x == this->tx && this->y == this->ty && !this->OnArrived()) return false;
	}

	if (this->state != CivilianState::Hiding) this->UpdateDrawCache();
	return true;
}

/** Recompute the drawing cache (height and screen position) and redraw the civilian if it changed. */
void Civilian::UpdateDrawCache()
{
	const int32_t height = RtsGroundHeight(this->x, this->y);
	this->z = height >= 0 ? height / RTS_SUBPIXELS : -((-height + RTS_SUBPIXELS - 1) / RTS_SUBPIXELS);
	this->screen = RtsToScreen(this->x, this->y, height);

	const Point &pt = this->screen;
	Rect r;
	r.left = pt.x - 8 * RTS_ZB;
	r.right = pt.x + 8 * RTS_ZB;
	r.top = pt.y - 15 * RTS_ZB;
	r.bottom = pt.y + 5 * RTS_ZB;

	if (r.left != this->coord.left || r.top != this->coord.top) {
		this->MarkDirty();
		this->coord = r;
		this->MarkDirty();
	} else if (this->moving) {
		this->MarkDirty();
	}
}

/** Redraw the civilian on all viewports. */
void Civilian::MarkDirty() const
{
	if (this->coord.left > this->coord.right) return;
	MarkAllViewportsDirty(this->coord.left, this->coord.top, this->coord.right, this->coord.bottom);
}

/* ---------------------------------------------------------------------------------------------- */
/* Coming out of the houses                                                                         */
/* ---------------------------------------------------------------------------------------------- */

/**
 * How many civilians a town keeps outside.
 * @param t The town.
 * @return The number of civilians.
 */
static uint RtsCivilianTarget(const Town *t)
{
	return std::min(RTS_CIV_MAX_PER_TOWN, (t->cache.population + RTS_CIV_POPULATION_PER_CIVILIAN / 2) / RTS_CIV_POPULATION_PER_CIVILIAN);
}

/**
 * Let a civilian come out of a random house of a town, if there is no fight nearby.
 * @param t The town.
 */
static void RtsTrySpawnCivilian(Town *t)
{
	const uint r2 = t->cache.squared_town_zone_radius[to_underlying(HouseZone::TownEdge)];
	const int r = std::max(1, static_cast<int>(RtsIntSqrt(r2)));

	for (int attempt = 0; attempt < 4; attempt++) {
		const int dx = static_cast<int>(RandomRange(2 * r + 1)) - r;
		const int dy = static_cast<int>(RandomRange(2 * r + 1)) - r;
		const int hx = static_cast<int>(TileX(t->xy)) + dx;
		const int hy = static_cast<int>(TileY(t->xy)) + dy;
		if (hx < 0 || hy < 0 || hx > static_cast<int>(Map::MaxX()) || hy > static_cast<int>(Map::MaxY())) continue;
		const TileIndex house = TileXY(hx, hy);
		if (!IsTileType(house, TileType::House) || GetTownIndex(house) != t->index || !IsHouseCompleted(house)) continue;

		/* The street in front of the house: preferably a road. */
		TileIndex street = INVALID_TILE;
		const uint first = RandomRange(4);
		for (uint i = 0; i < 4; i++) {
			auto [sx, sy] = _rts_straight_steps[(first + i) % 4];
			TileIndex tile = RtsNeighbour(house, sx, sy);
			if (tile == INVALID_TILE || !RtsIsTileWalkable(tile)) continue;
			if (street == INVALID_TILE || IsTileType(tile, TileType::Road)) street = tile;
			if (IsTileType(tile, TileType::Road)) break;
		}
		if (street == INVALID_TILE) continue;

		/* People stay inside while there is fighting nearby. */
		if (RtsIsFightNear(house)) return;

		Civilian *c = Civilian::Create();
		c->town = t->index;
		c->look = static_cast<uint8_t>(RandomRange(RTS_CIVILIAN_LOOKS));
		c->lane = static_cast<int8_t>((RandomRange(2) == 0 ? 1 : -1) * static_cast<int>(3 + RandomRange(4)));
		c->state = CivilianState::Walking;
		c->timer = static_cast<uint16_t>(RTS_CIV_STROLL_TICKS + RandomRange(RTS_CIV_STROLL_RANDOM));

		/* Start in the door of the house. */
		const Point hc = RtsTileCentre(house);
		const int ox = static_cast<int>(TileX(street)) - hx;
		const int oy = static_cast<int>(TileY(street)) - hy;
		const int32_t depth = RTS_TILE_UNITS / 2 - RTS_CIV_DOOR_DEPTH;
		const int32_t side = static_cast<int32_t>(RandomRange(97)) - 48;
		c->x = hc.x + ox * depth + oy * side;
		c->y = hc.y + oy * depth + ox * side;
		c->WalkTo(street);
		c->direction = RtsVectorToDirection(c->tx - c->x, c->ty - c->y);
		if (c->direction == Direction::Invalid) c->direction = Direction::S;
		c->UpdateDrawCache();
		return;
	}
}

/** Let civilians come out of the houses of towns that have too few people outside. */
static void RtsSpawnCivilians()
{
	static std::vector<uint16_t> counts;
	counts.assign(Town::GetPoolSize(), 0);
	for (const Civilian *c : Civilian::Iterate()) {
		if (c->town.base() < counts.size()) counts[c->town.base()]++;
	}

	for (Town *t : Town::Iterate()) {
		if (counts[t->index.base()] >= RtsCivilianTarget(t)) continue;
		if (!Civilian::CanAllocateItem()) return;
		RtsTrySpawnCivilian(t);
	}
}

/* ---------------------------------------------------------------------------------------------- */
/* Gunfire and death                                                                                */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Civilians near a shot hear it and panic.
 * @param shooter_x X of the shooter in RTS units.
 * @param shooter_y Y of the shooter in RTS units.
 * @param impact_x X where the bullet hit, in RTS units.
 * @param impact_y Y where the bullet hit, in RTS units.
 */
void RtsCiviliansHearShot(int32_t shooter_x, int32_t shooter_y, int32_t impact_x, int32_t impact_y)
{
	constexpr int64_t hear2 = RTS_CIV_HEAR_DISTANCE * RTS_CIV_HEAR_DISTANCE;
	constexpr int64_t impact2 = RTS_CIV_IMPACT_DISTANCE * RTS_CIV_IMPACT_DISTANCE;
	for (Civilian *c : Civilian::Iterate()) {
		if (!c->IsAlive()) continue;
		if (RtsDistanceSquared(c->x, c->y, shooter_x, shooter_y) <= hear2 || RtsDistanceSquared(c->x, c->y, impact_x, impact_y) <= impact2) {
			c->Panic(shooter_x, shooter_y);
		}
	}
}

/**
 * A civilian dies. The town dislikes the shooter's company.
 * @param c The civilian.
 * @param shooter Owner of the soldier who killed him.
 * @param deliberate Was he killed on purpose (the squad was ordered to shoot at him or his house)?
 */
static void RtsKillCivilian(Civilian *c, Owner shooter, bool deliberate)
{
	c->hp = 0;
	c->MarkDirty();
	RtsAddCivilianBody(c->x, c->y, c->direction, c->look, 0);

	Debug(Facility::Misc, Severity::Debug1, "[rts] Civilian {} of town {} killed by {} ({})", c->index, c->town, shooter, deliberate ? "on purpose" : "by accident");
	if (!Company::IsValidID(shooter)) return;
	Town *t = Town::GetIfValid(c->town);
	if (t == nullptr) t = ClosestTownFromTile(c->GetTile(), UINT_MAX);
	if (t == nullptr) return;

	Backup<CompanyID> cur_company(_current_company, shooter);
	ChangeTownRating(t, deliberate ? RTS_CIV_RATING_DELIBERATE : RTS_CIV_RATING_ACCIDENT, RATING_MINIMUM, DoCommandFlag::Execute);
	cur_company.Restore();
}

/**
 * A bullet hits a civilian.
 * @param c The civilian.
 * @param damage Damage of the bullet.
 * @param shooter Owner of the soldier who shot.
 * @param deliberate Did the soldier shoot at this civilian on purpose?
 * @param from_x X of the shooter in RTS units.
 * @param from_y Y of the shooter in RTS units.
 */
void RtsHitCivilian(Civilian *c, uint damage, Owner shooter, bool deliberate, int32_t from_x, int32_t from_y)
{
	if (!c->IsAlive()) return;
	c->hp = static_cast<uint8_t>(c->hp > damage ? c->hp - damage : 0);
	if (c->IsAlive()) {
		c->Panic(from_x, from_y);
		return;
	}
	RtsKillCivilian(c, shooter, deliberate);
}

/**
 * A house collapsed under gunfire: the people hiding in it die.
 * @param tiles The tiles of the house.
 * @param shooter Owner of the soldier whose bullet made it collapse.
 * @param deliberate Was the squad ordered to shoot at this house?
 */
void RtsCiviliansHouseCollapsed(std::span<const TileIndex> tiles, Owner shooter, bool deliberate)
{
	for (Civilian *c : Civilian::Iterate()) {
		if (c->state != CivilianState::Hiding || !c->IsAlive()) continue;
		if (std::ranges::find(tiles, c->house) == tiles.end()) continue;
		/* Found in the ruins. */
		const Point centre = RtsTileCentre(c->house);
		c->x = (c->x + centre.x) / 2;
		c->y = (c->y + centre.y) / 2;
		RtsKillCivilian(c, shooter, deliberate);
	}
}

/** Run one game tick of all civilians. Called from RtsGameTick() after the squads. */
void RtsCivilianTick()
{
	/* Remove the civilians killed in this tick; their bodies are already shown. */
	static std::vector<CivilianID> gone;
	gone.clear();
	for (const Civilian *c : Civilian::Iterate()) {
		if (!c->IsAlive()) gone.push_back(c->index);
	}
	for (CivilianID id : gone) delete Civilian::Get(id);

	gone.clear();
	for (Civilian *c : Civilian::Iterate()) {
		if (!c->Tick()) gone.push_back(c->index);
	}
	for (CivilianID id : gone) delete Civilian::Get(id);

	if (TimerGameTick::counter % RTS_CIV_SPAWN_INTERVAL == 0) RtsSpawnCivilians();
}

/**
 * Mix the state of the civilians into the network checksum.
 * @param hash The checksum so far (FNV-1a).
 * @return The new checksum.
 */
uint32_t RtsCivilianChecksum(uint32_t hash)
{
	auto mix = [&hash](uint32_t v) {
		for (int i = 0; i < 4; i++) {
			hash ^= (v >> (i * 8)) & 0xFF;
			hash *= 16777619U;
		}
	};
	for (const Civilian *c : Civilian::Iterate()) {
		mix(c->index.base());
		mix(c->town.base());
		mix(to_underlying(c->state));
		mix(c->look);
		mix(to_underlying(c->direction));
		mix(c->hp);
		mix(static_cast<uint32_t>(c->lane));
		mix(static_cast<uint32_t>(c->x));
		mix(static_cast<uint32_t>(c->y));
		mix(static_cast<uint32_t>(c->tx));
		mix(static_cast<uint32_t>(c->ty));
		mix(c->from.base());
		mix(c->house.base());
		mix(c->timer);
		mix(static_cast<uint32_t>(c->danger_x));
		mix(static_cast<uint32_t>(c->danger_y));
	}
	return hash;
}

/** Check the civilians after loading a game and rebuild their drawing caches. */
void RtsCivilianAfterLoad()
{
	/* Only repair what cannot happen in a good savegame: a game sent to a joining client must stay exactly as it is.
	 * (Civilians killed in the last tick are removed in the next one, like on the server.) */
	for (Civilian *c : Civilian::Iterate()) {
		if (!Town::IsValidID(c->town) || c->state >= CivilianState::End) {
			delete c;
			continue;
		}
		if (c->state == CivilianState::Hiding && c->house == INVALID_TILE) c->state = CivilianState::Walking;
	}
	for (Civilian *c : Civilian::Iterate()) {
		c->coord = {INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN};
		if (c->IsVisible()) c->UpdateDrawCache();
	}
	for (Squad *sq : Squad::Iterate()) {
		if (!Civilian::IsValidID(sq->fire_civ)) sq->fire_civ = CivilianID::Invalid();
		if (sq->fire_tile >= Map::Size() && sq->fire_tile != INVALID_TILE) sq->fire_tile = INVALID_TILE;
	}
}
