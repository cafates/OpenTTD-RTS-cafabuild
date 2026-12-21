/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_combat.cpp Weapons, shooting and damage of the RTS units.
 *
 * Model of a shot:
 *  - a soldier aims at an enemy soldier it can see (no house or other building on the line);
 *  - the bullet leaves with a random sideways error, larger for worse weapons and when walking;
 *  - the bullet flies in a straight line and hits the first thing on its way: any soldier
 *    (also one of the own side), a house, a vehicle, another building; trees stop some bullets;
 *  - a bullet that hits nothing falls to the ground after 5/4 of the range of the weapon.
 * So accuracy, cover and friendly fire all come from the same simple geometry.
 *
 * Houses collect damage and collapse; the town then likes the shooter's company less.
 * Vehicles lose reliability when hit, break down, and are destroyed when it reaches zero
 * (servicing at a depot repairs them).
 *
 * Everything here runs in the game loop on every client: only integer maths and the
 * synchronised Random(), and lists are processed in pool order.
 */

#include "../stdafx.h"
#include "../core/backup_type.hpp"
#include "../core/random_func.hpp"
#include "../clear_map.h"
#include "../command_type.h"
#include "../debug.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../effectvehicle_func.h"
#include "../house.h"
#include "../landscape.h"
#include "../map_func.h"
#include "../newgrf_house.h"
#include "../news_func.h"
#include "../object_map.h"
#include "../rail_map.h"
#include "../road_map.h"
#include "../settings_type.h"
#include "../sound_func.h"
#include "../station_map.h"
#include "../strings_func.h"
#include "../tile_map.h"
#include "../town.h"
#include "../tree_map.h"
#include "../vehicle_base.h"
#include "../vehicle_func.h"
#include "../viewport_func.h"
#include "../window_func.h"
#include "../timer/timer_game_tick.h"
#include "rts_civilian.h"
#include "rts_combat.h"
#include "rts_effects.h"
#include "rts_gui.h"
#include "rts_unit.h"

#include "table/strings.h"

#include "../safeguards.h"

/** The weapons, in the order of #RtsWeapon. See rts/README or the brief for the balance. */
static const RtsWeaponInfo _rts_weapons[] = {
	/* name     range                    burst gap reload random dmg_min dmg_max spread moving_spread */
	{ "rifle", 7 * RTS_TILE_UNITS,       1,    0,  50,    40,     15,     25,     210,   500 },
	{ "smg",   4 * RTS_TILE_UNITS,       4,    4,  60,    40,      3,      7,     300,   420 },
	{ "mg",    9 * RTS_TILE_UNITS,       8,    3, 100,    60,      4,      7,     360,  1300 },
};
static_assert(std::size(_rts_weapons) == to_underlying(RtsWeapon::End));

/** A bullet passing closer than this to the centre of a soldier hits him (RTS units, 1.75 world pixels). */
static constexpr int RTS_HIT_RADIUS = 28;
/** Soldiers do not shoot when a soldier of their own side is this close to the line of fire. */
static constexpr int RTS_FRIEND_CLEARANCE = 40;
/** Step when following the flight of a bullet, in RTS units (2 world pixels). */
static constexpr int RTS_BULLET_STEP = 32;
/** Step when checking whether a soldier can see another, in RTS units (4 world pixels). */
static constexpr int RTS_SIGHT_STEP = 64;
/** Height above the ground at which bullets fly, in world pixels. */
static constexpr int RTS_BULLET_HEIGHT = 6;
/** Chance (per 1024) that each tree on a tile stops a bullet flying through it. A tile has 1 to 4 trees. */
static constexpr uint RTS_TREE_STOP_CHANCE = 80;
/** How many visible enemies a soldier considers when it looks for a target. */
static constexpr uint RTS_TARGET_CANDIDATES = 4;
/** Soldiers look for a better target this often (in ticks), between bursts. */
static constexpr uint RTS_RETARGET_INTERVAL = 32;
/** Time to aim at a new target, in ticks (plus up to the same again at random). */
static constexpr uint16_t RTS_AIM_TICKS = 15;
/** Time a soldier waits when a friend stands in the line of fire, in ticks. */
static constexpr uint16_t RTS_BLOCKED_WAIT_TICKS = 10;
/** A squad ordered to shoot at a civilian or a house checks this often (in ticks) whether it can shoot or must walk closer. */
static constexpr uint RTS_FIRE_ORDER_THINK_INTERVAL = 8;

/** Damage a road vehicle takes before it is destroyed (from full reliability). */
static constexpr uint RTS_ROAD_VEHICLE_HP = 160;
/** Damage a train takes before it is destroyed (from full reliability). */
static constexpr uint RTS_TRAIN_HP = 480;
/** Damage a ship takes before it is disabled (from full reliability). */
static constexpr uint RTS_SHIP_HP = 640;
/** Chance (1 in N) that a hit makes a vehicle break down. */
static constexpr uint RTS_VEHICLE_BREAKDOWN_CHANCE = 4;

std::map<TileIndex, RtsHouseDamage> _rts_house_damage;

/**
 * Get the properties of a weapon.
 * @param weapon The weapon.
 * @return The properties.
 */
const RtsWeaponInfo &RtsGetWeaponInfo(RtsWeapon weapon)
{
	if (weapon >= RtsWeapon::End) weapon = RtsWeapon::Rifle;
	return _rts_weapons[to_underlying(weapon)];
}

/**
 * Find a weapon by its name in console commands (or the first letter of it).
 * @param name The name.
 * @return The weapon, or std::nullopt if there is no such weapon.
 */
std::optional<RtsWeapon> RtsParseWeapon(std::string_view name)
{
	for (uint i = 0; i < std::size(_rts_weapons); i++) {
		std::string_view w = _rts_weapons[i].name;
		if (name == w || (name.size() == 1 && name[0] == w[0])) return static_cast<RtsWeapon>(i);
	}
	if (name == "rifles") return RtsWeapon::Rifle;
	if (name == "machinegun") return RtsWeapon::MachineGun;
	return std::nullopt;
}

/* ---------------------------------------------------------------------------------------------- */
/* What bullets do on a tile                                                                        */
/* ---------------------------------------------------------------------------------------------- */

/** What a tile does to a bullet flying over it. */
enum class RtsTileCover : uint8_t {
	Open, ///< Nothing in the way.
	Trees, ///< Trees stop some bullets.
	House, ///< A town house: stops the bullet and takes damage.
	Solid, ///< Another building: stops the bullet.
};

/**
 * What a tile does to a bullet.
 * @param tile The tile.
 * @return The kind of cover.
 */
static RtsTileCover RtsGetTileCover(TileIndex tile)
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
 * Can a soldier at one point see and shoot at another point? Houses and other buildings block the view, trees do not.
 * @param x1 X of the shooter in RTS units.
 * @param y1 Y of the shooter in RTS units.
 * @param x2 X of the target in RTS units.
 * @param y2 Y of the target in RTS units.
 * @return \c true if nothing blocks the line.
 */
static bool RtsHasLineOfFire(int32_t x1, int32_t y1, int32_t x2, int32_t y2)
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
		if (cover == RtsTileCover::House || cover == RtsTileCover::Solid) return false;
	}
	return true;
}

/* ---------------------------------------------------------------------------------------------- */
/* Damage to houses                                                                                 */
/* ---------------------------------------------------------------------------------------------- */

/**
 * How much damage a house takes before it collapses. Bigger houses (more people) last longer.
 * @param hs The house.
 * @return The hit points.
 */
static uint RtsHouseHitPoints(const HouseSpec *hs)
{
	return Clamp<uint>(250 + 8 * hs->population, 250, 1600);
}

/**
 * A bullet hits a house: it collects damage and collapses when it took too much.
 * The town then dislikes the shooting company as much as if it had bulldozed the house.
 * @param tile Any tile of the house.
 * @param damage Damage of the bullet.
 * @param shooter Owner of the soldier who shot.
 * @param deliberate Was the squad ordered to shoot at this house? Matters for the people hiding in it.
 */
static void RtsDamageHouse(TileIndex tile, uint damage, Owner shooter, bool deliberate)
{
	if (!IsTileType(tile, TileType::House)) return;

	HouseID house = GetHouseType(tile);
	const TileIndex north = tile + GetHouseNorthPart(house); // Changes 'house' to the type of the northern tile.
	const HouseSpec *hs = HouseSpec::Get(house);

	/* Some houses of NewGRFs cannot be destroyed. */
	Backup<CompanyID> check_company(_current_company, shooter);
	bool can_delete = hs->remove_rating_decrease <= RATING_MAXIMUM && CanDeleteHouse(north);
	check_company.Restore();
	if (!can_delete) return;

	RtsHouseDamage &hd = _rts_house_damage[north];
	if (hd.tile != north || hd.house != house) hd = { north, house, 0 };
	hd.damage = static_cast<uint16_t>(std::min<uint>(UINT16_MAX, hd.damage + damage));
	if (hd.damage < RtsHouseHitPoints(hs)) return;

	/* The house collapses. */
	_rts_house_damage.erase(north);

	std::vector<TileIndex> tiles = { north };
	if (hs->building_flags.Any(BUILDING_2_TILES_Y)) tiles.push_back(north + TileDiffXY(0, 1));
	if (hs->building_flags.Any(BUILDING_2_TILES_X)) tiles.push_back(north + TileDiffXY(1, 0));
	if (hs->building_flags.Any(BUILDING_HAS_4_TILES)) tiles.push_back(north + TileDiffXY(1, 1));

	Town *t = Town::GetByTile(north);
	Backup<CompanyID> rating_company(_current_company, shooter);
	ChangeTownRating(t, -hs->remove_rating_decrease, RATING_HOUSE_MINIMUM, DoCommandFlag::Execute);
	rating_company.Restore();
	ClearTownHouse(t, north);
	RtsCiviliansHouseCollapsed(tiles, shooter, deliberate);

	for (TileIndex ruin : tiles) {
		if (!IsTileType(ruin, TileType::Clear)) continue;
		/* Ruins: rough land with smoke. */
		SetClearGroundDensity(ruin, ClearGround::Rough, 3);
		MarkTileDirtyByTile(ruin);
		int x = TileX(ruin) * TILE_SIZE + TILE_SIZE / 2;
		int y = TileY(ruin) * TILE_SIZE + TILE_SIZE / 2;
		CreateEffectVehicleAbove(x, y, 4, EV_EXPLOSION_SMALL);
		CreateEffectVehicleAbove(x, y, 2, EV_CRASH_SMOKE);
	}
	if (_settings_client.sound.disaster) SndPlayTileFx(SND_12_EXPLOSION, north);
}

/**
 * Forget the damage of houses that are gone or were replaced. Called once a day.
 */
void RtsCombatDailyLoop()
{
	std::erase_if(_rts_house_damage, [](const auto &it) {
		TileIndex tile = it.first;
		return tile >= Map::Size() || !IsTileType(tile, TileType::House) || GetHouseType(tile) != it.second.house;
	});
}

/**
 * Mix the combat state that is not stored in the units into the network checksum.
 * @param hash The checksum so far (FNV-1a).
 * @return The new checksum.
 */
uint32_t RtsCombatChecksum(uint32_t hash)
{
	for (const auto &[tile, hd] : _rts_house_damage) {
		for (uint32_t v : { tile.base(), static_cast<uint32_t>(hd.house), static_cast<uint32_t>(hd.damage) }) {
			for (int i = 0; i < 4; i++) {
				hash ^= (v >> (i * 8)) & 0xFF;
				hash *= 16777619U;
			}
		}
	}
	return hash;
}

/* ---------------------------------------------------------------------------------------------- */
/* Damage to vehicles                                                                               */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Can a bullet hit this vehicle? Only vehicles on the ground that are not hidden or wrecked.
 * @param v The vehicle.
 * @return \c true if it can be hit.
 */
static bool RtsCanShootVehicle(const Vehicle *v)
{
	if (v->type != VehicleType::Train && v->type != VehicleType::Road && v->type != VehicleType::Ship) return false;
	return !v->vehstatus.Any({VehState::Hidden, VehState::Crashed});
}

/**
 * Find the vehicle a bullet hits at a point.
 * @param tile The tile of the point.
 * @param x X of the point in RTS units.
 * @param y Y of the point in RTS units.
 * @return The vehicle, or \c nullptr.
 */
static Vehicle *RtsVehicleAt(TileIndex tile, int32_t x, int32_t y)
{
	const int wx = x / RTS_SUBPIXELS;
	const int wy = y / RTS_SUBPIXELS;
	const int wz = GetSlopePixelZ(wx, wy) + RTS_BULLET_HEIGHT;

	/* The order of the vehicles on a tile is not the same everywhere: take the lowest index. */
	Vehicle *best = nullptr;
	for (Vehicle *v : VehiclesOnTile(tile)) {
		if (!RtsCanShootVehicle(v)) continue;
		const int x0 = v->x_pos + v->bounds.origin.x;
		const int y0 = v->y_pos + v->bounds.origin.y;
		const int z0 = v->z_pos + v->bounds.origin.z;
		if (wx < x0 - 1 || wx > x0 + v->bounds.extent.x || wy < y0 - 1 || wy > y0 + v->bounds.extent.y) continue;
		if (wz < z0 - 2 || wz > z0 + v->bounds.extent.z + 2) continue;
		if (best == nullptr || v->index < best->index) best = v;
	}
	return best;
}

/**
 * A vehicle is destroyed by gunfire.
 * @param v The front of the vehicle.
 */
static void RtsDestroyVehicle(Vehicle *v)
{
	uint victims = v->Crash();
	AddTileNewsItem(GetEncodedString(STR_NEWS_RTS_VEHICLE_DESTROYED, victims),
		v->owner == _local_company ? NewsType::Accident : NewsType::AccidentOther, v->tile);
	CreateEffectVehicleRel(v, 4, 4, 8, EV_EXPLOSION_LARGE);
	if (_settings_client.sound.disaster) SndPlayVehicleFx(SND_12_EXPLOSION, v);
}

/**
 * A bullet hits a vehicle: it loses reliability and may break down. Without reliability left it is destroyed.
 * @param v The hit part of the vehicle.
 * @param damage Damage of the bullet.
 */
static void RtsDamageVehicle(Vehicle *v, uint damage)
{
	Vehicle *front = v->First();
	uint hp;
	switch (front->type) {
		case VehicleType::Road: hp = RTS_ROAD_VEHICLE_HP; break;
		case VehicleType::Train: hp = RTS_TRAIN_HP; break;
		default: hp = RTS_SHIP_HP; break;
	}
	const uint loss = damage * 0x10000 / hp;

	if (front->reliability > loss || front->type == VehicleType::Ship) {
		/* Ships cannot sink yet: they stay broken down. */
		front->reliability = static_cast<uint16_t>(front->reliability > loss ? front->reliability - loss : 0);
		bool disabled = front->reliability == 0;
		if (front->breakdown_ctr == 0 && (disabled || RandomRange(RTS_VEHICLE_BREAKDOWN_CHANCE) == 0)) {
			/* Break down in the next tick, for 7 to 14 seconds. */
			front->breakdown_ctr = 2;
			front->breakdown_delay = static_cast<uint8_t>(0x80 + GB(Random(), 0, 7));
		}
		SetWindowDirty(WindowClass::VehicleDetails, front->index);
		return;
	}

	front->reliability = 0;
	RtsDestroyVehicle(front);
}

/* ---------------------------------------------------------------------------------------------- */
/* Orders to shoot at a civilian or a house (Shift + right click)                                   */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Northern tile of a house, which identifies the whole house.
 * @param tile Any tile of the house.
 * @return The northern tile.
 */
static TileIndex RtsHouseNorthTile(TileIndex tile)
{
	HouseID house = GetHouseType(tile);
	return tile + GetHouseNorthPart(house);
}

/**
 * Is a tile part of the house a squad was ordered to shoot at?
 * @param sq The squad.
 * @param tile The tile.
 * @return \c true if the squad shoots at this house on purpose.
 */
static bool RtsIsFireOrderHouse(const Squad *sq, TileIndex tile)
{
	return sq->fire_tile != INVALID_TILE && IsTileType(tile, TileType::House) && RtsHouseNorthTile(tile) == sq->fire_tile;
}

/**
 * Where to aim when a squad was ordered to shoot at a civilian or a house.
 * At a house, everybody aims at the point of its walls closest to him, so a soldier next to the house can always hit it.
 * @param sq The squad.
 * @param from_x X of the soldier (or the squad) who aims, in RTS units.
 * @param from_y Y of the soldier (or the squad) who aims, in RTS units.
 * @param[out] x X of the point in RTS units.
 * @param[out] y Y of the point in RTS units.
 * @return \c false if there is no such order, or its target is gone (dead, hidden, collapsed).
 */
static bool RtsGetFireOrderPoint(const Squad *sq, int32_t from_x, int32_t from_y, int32_t &x, int32_t &y)
{
	if (sq->fire_civ != CivilianID::Invalid()) {
		const Civilian *c = Civilian::GetIfValid(sq->fire_civ);
		if (c == nullptr || !c->IsVisible()) return false;
		x = c->x;
		y = c->y;
		return true;
	}

	if (sq->fire_tile == INVALID_TILE || !IsTileType(sq->fire_tile, TileType::House)) return false;
	const TileIndex north = sq->fire_tile;
	if (RtsHouseNorthTile(north) != north) return false; // Another house was built there.

	const HouseSpec *hs = HouseSpec::Get(GetHouseType(north));
	const int size_x = hs->building_flags.Any(BUILDING_2_TILES_X) ? 2 : 1;
	const int size_y = hs->building_flags.Any(BUILDING_2_TILES_Y) ? 2 : 1;
	/* Slightly inside the walls, so the point is on the tile of the house. */
	constexpr int32_t INSET = RTS_TILE_UNITS / 8;
	const int32_t x0 = TileX(north) * RTS_TILE_UNITS + INSET;
	const int32_t y0 = TileY(north) * RTS_TILE_UNITS + INSET;
	x = Clamp(from_x, x0, x0 + size_x * RTS_TILE_UNITS - 2 * INSET);
	y = Clamp(from_y, y0, y0 + size_y * RTS_TILE_UNITS - 2 * INSET);
	return true;
}

/* ---------------------------------------------------------------------------------------------- */
/* Shooting                                                                                         */
/* ---------------------------------------------------------------------------------------------- */

/** What a bullet hit. */
struct RtsBulletHit {
	enum class Kind : uint8_t {
		Ground, ///< Nothing: fell to the ground at the end of its flight.
		Soldier, ///< A soldier.
		Civilian, ///< A civilian.
		House, ///< A town house.
		Solid, ///< Another building.
		Trees, ///< Stopped by trees.
		Vehicle, ///< A vehicle.
	};
	Kind kind = Kind::Ground; ///< What was hit.
	int64_t dist = 0; ///< Distance from the shooter, in RTS units.
	Soldier *soldier = nullptr; ///< The soldier that was hit.
	Vehicle *vehicle = nullptr; ///< The vehicle that was hit.
	TileIndex tile = INVALID_TILE; ///< The tile that was hit.
	Civilian *civilian = nullptr; ///< The civilian that was hit.
};

/**
 * Follow the flight of a bullet and find what it hits first.
 * @param shooter The soldier who shot.
 * @param vx X of the flight direction, scaled to a length of 1024.
 * @param vy Y of the flight direction, scaled to a length of 1024.
 * @param max_dist How far the bullet flies, in RTS units.
 * @return What the bullet hit.
 */
static RtsBulletHit RtsTraceBullet(const Soldier *shooter, int64_t vx, int64_t vy, int64_t max_dist)
{
	RtsBulletHit hit;
	hit.dist = max_dist;
	const int32_t sx = shooter->x;
	const int32_t sy = shooter->y;

	/* The nearest soldier on the line, of any side. */
	for (Soldier *o : Soldier::Iterate()) {
		if (o == shooter || !o->IsAlive()) continue;
		const int64_t px = o->x - sx;
		const int64_t py = o->y - sy;
		const int64_t along = (px * vx + py * vy) / 1024;
		if (along <= RTS_SUBPIXELS || along >= hit.dist) continue;
		if (std::abs(px * vy - py * vx) / 1024 >= RTS_HIT_RADIUS) continue;
		hit.kind = RtsBulletHit::Kind::Soldier;
		hit.dist = along;
		hit.soldier = o;
	}

	/* Civilians in the street are hit just the same. */
	for (Civilian *c : Civilian::Iterate()) {
		if (!c->IsVisible()) continue;
		const int64_t px = c->x - sx;
		const int64_t py = c->y - sy;
		const int64_t along = (px * vx + py * vy) / 1024;
		if (along <= RTS_SUBPIXELS || along >= hit.dist) continue;
		if (std::abs(px * vy - py * vx) / 1024 >= RTS_HIT_RADIUS) continue;
		hit.kind = RtsBulletHit::Kind::Civilian;
		hit.dist = along;
		hit.soldier = nullptr;
		hit.civilian = c;
	}

	/* Buildings, trees and vehicles before that. */
	const TileIndex start_tile = RtsTileAt(sx, sy);
	const int64_t max_x = static_cast<int64_t>(Map::SizeX()) * RTS_TILE_UNITS;
	const int64_t max_y = static_cast<int64_t>(Map::SizeY()) * RTS_TILE_UNITS;
	TileIndex last = start_tile;
	bool vehicles_here = false;
	for (int64_t d = RTS_BULLET_STEP; d < hit.dist; d += RTS_BULLET_STEP) {
		const int64_t px = sx + vx * d / 1024;
		const int64_t py = sy + vy * d / 1024;
		if (px < 0 || py < 0 || px >= max_x || py >= max_y) {
			return { RtsBulletHit::Kind::Ground, d - RTS_BULLET_STEP };
		}
		const TileIndex tile = TileXY(static_cast<uint>(px / RTS_TILE_UNITS), static_cast<uint>(py / RTS_TILE_UNITS));
		if (tile != last) {
			last = tile;
			switch (RtsGetTileCover(tile)) {
				case RtsTileCover::House: return { RtsBulletHit::Kind::House, d, nullptr, nullptr, tile };
				case RtsTileCover::Solid: return { RtsBulletHit::Kind::Solid, d, nullptr, nullptr, tile };
				case RtsTileCover::Trees:
					/* The trees of the shooter's own tile do not stop his bullets. */
					if (tile != start_tile && RandomRange(1024) < GetTreeCount(tile) * RTS_TREE_STOP_CHANCE) {
						return { RtsBulletHit::Kind::Trees, d, nullptr, nullptr, tile };
					}
					break;
				default: break;
			}
			vehicles_here = HasVehicleOnTile(tile, RtsCanShootVehicle);
		}
		if (vehicles_here) {
			Vehicle *v = RtsVehicleAt(tile, static_cast<int32_t>(px), static_cast<int32_t>(py));
			if (v != nullptr) return { RtsBulletHit::Kind::Vehicle, d, nullptr, v, tile };
		}
	}
	return hit;
}

/**
 * Is there a soldier of the shooter's side close to the line of fire?
 * @param owner The shooter's side.
 * @param s The shooter.
 * @param tx X of the target in RTS units.
 * @param ty Y of the target in RTS units.
 * @return \c true if the shooter should not fire.
 */
static bool RtsFriendInLineOfFire(Owner owner, const Soldier *s, int32_t tx, int32_t ty)
{
	const int64_t dx = tx - s->x;
	const int64_t dy = ty - s->y;
	const int64_t len = static_cast<int64_t>(RtsIntSqrt(static_cast<uint64_t>(dx * dx + dy * dy)));
	if (len == 0) return false;

	/* Squads whose centre is further than this from both ends cannot have a soldier on the line. */
	const int64_t reach = len + 2 * RTS_TILE_UNITS;
	for (const Squad *sq : Squad::Iterate()) {
		if (sq->owner != owner) continue;
		if (RtsDistanceSquared(sq->x, sq->y, s->x, s->y) > reach * reach) continue;
		for (SoldierID id : sq->soldiers) {
			const Soldier *f = Soldier::Get(id);
			if (f == s || !f->IsAlive()) continue;
			const int64_t px = f->x - s->x;
			const int64_t py = f->y - s->y;
			const int64_t along = px * dx + py * dy;
			if (along <= 0 || along >= len * len) continue;
			if (std::abs(px * dy - py * dx) < RTS_FRIEND_CLEARANCE * len) return true;
		}
	}
	return false;
}

/**
 * Find an enemy soldier to shoot at: preferably one of the squad's enemy squad, else any enemy in range.
 * Of the enemies in range, a few are tried in a random order; the first one in sight is taken.
 * @param sq The shooter's squad.
 * @param s The shooter.
 * @param wi The shooter's weapon.
 * @return The target, or \c nullptr.
 */
static Soldier *RtsFindTarget(const Squad *sq, const Soldier *s, const RtsWeaponInfo &wi)
{
	static std::vector<Soldier *> candidates;
	const int64_t range2 = static_cast<int64_t>(wi.range) * wi.range;

	auto collect = [&](const Squad *enemy) {
		for (SoldierID id : enemy->soldiers) {
			Soldier *e = Soldier::Get(id);
			if (e->IsAlive() && RtsDistanceSquared(s->x, s->y, e->x, e->y) <= range2) candidates.push_back(e);
		}
	};
	auto pick = [&]() -> Soldier * {
		const uint n = static_cast<uint>(candidates.size());
		if (n == 0) return nullptr;
		const uint start = RandomRange(n);
		for (uint i = 0; i < std::min(n, RTS_TARGET_CANDIDATES); i++) {
			Soldier *e = candidates[(start + i) % n];
			if (RtsHasLineOfFire(s->x, s->y, e->x, e->y)) return e;
		}
		return nullptr;
	};

	const Squad *enemy = Squad::GetIfValid(sq->enemy);
	if (enemy != nullptr && RtsAreEnemies(sq->owner, enemy->owner)) {
		candidates.clear();
		collect(enemy);
		Soldier *e = pick();
		if (e != nullptr) return e;
	}

	/* Any other enemy in range. */
	candidates.clear();
	const int64_t reach = wi.range + 2 * RTS_TILE_UNITS;
	for (const Squad *o : Squad::Iterate()) {
		if (o == enemy || !RtsAreEnemies(sq->owner, o->owner)) continue;
		if (RtsDistanceSquared(s->x, s->y, o->x, o->y) > reach * reach) continue;
		collect(o);
	}
	return pick();
}

/**
 * Is the current target of a soldier still a living enemy?
 * @param sq The soldier's squad.
 * @param s The soldier.
 * @return \c true if it has a valid target.
 */
bool RtsSoldierHasEnemyTarget(const Squad *sq, const Soldier *s)
{
	const Soldier *t = Soldier::GetIfValid(s->target);
	if (t == nullptr || !t->IsAlive()) return false;
	const Squad *tsq = Squad::GetIfValid(t->squad);
	return tsq != nullptr && RtsAreEnemies(sq->owner, tsq->owner);
}

/**
 * Fire one bullet at a point.
 * @param sq The shooter's squad.
 * @param s The shooter.
 * @param tx X of the target in RTS units.
 * @param ty Y of the target in RTS units.
 * @param wi The shooter's weapon.
 */
static void RtsShoot(const Squad *sq, Soldier *s, int32_t tx, int32_t ty, const RtsWeaponInfo &wi)
{
	const int64_t dx = tx - s->x;
	const int64_t dy = ty - s->y;
	const int64_t len = std::max<int64_t>(1, RtsIntSqrt(static_cast<uint64_t>(dx * dx + dy * dy)));

	/* Aiming error: the sum of two random numbers, so small errors are more common than large ones. */
	const int spread = s->moving ? wi.moving_spread : wi.spread;
	const int err = (static_cast<int>(RandomRange(2 * spread + 1)) - spread + static_cast<int>(RandomRange(2 * spread + 1)) - spread) / 2;

	/* Direction of the flight with a length of 1024, turned sideways by the error. */
	const int64_t ux = dx * 1024 / len;
	const int64_t uy = dy * 1024 / len;
	int64_t vx = ux - uy * err / 1024;
	int64_t vy = uy + ux * err / 1024;
	const int64_t vlen = std::max<int64_t>(1, RtsIntSqrt(static_cast<uint64_t>(vx * vx + vy * vy)));
	vx = vx * 1024 / vlen;
	vy = vy * 1024 / vlen;

	const RtsBulletHit hit = RtsTraceBullet(s, vx, vy, static_cast<int64_t>(wi.range) * 5 / 4);
	const uint damage = wi.damage_min + RandomRange(wi.damage_max - wi.damage_min + 1);

	const int32_t ex = s->x + static_cast<int32_t>(vx * hit.dist / 1024);
	const int32_t ey = s->y + static_cast<int32_t>(vy * hit.dist / 1024);
	const uint16_t travel = RtsBulletTravelTicks(hit.dist);

	switch (hit.kind) {
		case RtsBulletHit::Kind::Soldier:
			hit.soldier->hp = static_cast<uint8_t>(hit.soldier->hp > damage ? hit.soldier->hp - damage : 0);
			hit.soldier->MarkDirty(); // Health bar.
			RtsAddImpact(RtsEffectType::BloodSpurt, hit.soldier->x, hit.soldier->y, travel);
			break;

		case RtsBulletHit::Kind::Civilian:
			RtsAddImpact(RtsEffectType::BloodSpurt, hit.civilian->x, hit.civilian->y, travel);
			RtsHitCivilian(hit.civilian, damage, sq->owner, hit.civilian->index == sq->fire_civ, s->x, s->y);
			break;

		case RtsBulletHit::Kind::House:
			RtsDamageHouse(hit.tile, damage, sq->owner, RtsIsFireOrderHouse(sq, hit.tile));
			RtsAddImpact(RtsEffectType::Spark, ex, ey, travel);
			break;

		case RtsBulletHit::Kind::Solid:
			RtsAddImpact(RtsEffectType::Spark, ex, ey, travel);
			break;

		case RtsBulletHit::Kind::Vehicle:
			RtsDamageVehicle(hit.vehicle, damage);
			RtsAddImpact(RtsEffectType::Spark, ex, ey, travel);
			break;

		case RtsBulletHit::Kind::Trees:
		case RtsBulletHit::Kind::Ground:
			RtsAddImpact(RtsEffectType::Dust, ex, ey, travel);
			break;
	}

	RtsAddTracer(s->x, s->y, ex, ey);
	RtsCiviliansHearShot(s->x, s->y, ex, ey);
	s->aim_dir = RtsVectorToDirection(dx, dy) == Direction::Invalid ? s->direction : RtsVectorToDirection(dx, dy);
	s->fire_anim = 6;
	s->MarkDirty();
}

/**
 * Count a shot of a soldier: the next shot of the burst comes soon, after the burst he reloads.
 * @param s The soldier.
 * @param wi His weapon.
 */
static void RtsAfterShot(Soldier *s, const RtsWeaponInfo &wi)
{
	if (s->burst_left == 0) s->burst_left = wi.burst;
	s->burst_left--;
	if (s->burst_left > 0) {
		s->cooldown = wi.burst_gap;
	} else {
		s->cooldown = static_cast<uint16_t>(wi.reload + RandomRange(wi.reload_random + 1));
	}
}

/**
 * A soldier without an enemy to shoot at carries out the order of his squad to shoot at a civilian or a house.
 * @param sq The soldier's squad.
 * @param s The soldier.
 * @param wi The soldier's weapon.
 * @return \c true if the soldier is busy with that order (shooting or waiting for the next shot).
 */
static bool RtsSoldierShootAtOrder(const Squad *sq, Soldier *s, const RtsWeaponInfo &wi)
{
	if (sq->fire_civ == CivilianID::Invalid() && sq->fire_tile == INVALID_TILE) return false;

	int32_t ax, ay;
	if (!RtsGetFireOrderPoint(sq, s->x, s->y, ax, ay)) return false;
	if (RtsDistanceSquared(s->x, s->y, ax, ay) > static_cast<int64_t>(wi.range) * wi.range) return false;
	if (s->cooldown > 0) return true;

	if (!RtsHasLineOfFire(s->x, s->y, ax, ay) || RtsFriendInLineOfFire(sq->owner, s, ax, ay)) {
		/* Cannot see it from here, or a friend is in the way: try again in a moment. */
		s->cooldown = RTS_BLOCKED_WAIT_TICKS;
		s->burst_left = 0;
		return true;
	}

	RtsShoot(sq, s, ax, ay, wi);
	RtsAfterShot(s, wi);
	return true;
}

/**
 * Run the fighting of one soldier for one tick: choose a target and shoot.
 * Called after the soldier moved in this tick.
 * @param sq The soldier's squad.
 * @param s The soldier.
 */
void RtsSoldierCombatTick(Squad *sq, Soldier *s)
{
	if (s->fire_anim > 0 && --s->fire_anim == 0) s->MarkDirty();
	if (s->cooldown > 0) s->cooldown--;

	const RtsWeaponInfo &wi = RtsGetWeaponInfo(sq->weapon);
	const int64_t range2 = static_cast<int64_t>(wi.range) * wi.range;

	Soldier *t = RtsSoldierHasEnemyTarget(sq, s) ? Soldier::Get(s->target) : nullptr;
	if (t != nullptr && RtsDistanceSquared(s->x, s->y, t->x, t->y) > range2) t = nullptr;
	/* Between bursts, now and then check that the target can still be seen; if not, look for another one. */
	const bool rethink = s->burst_left == 0 && (TimerGameTick::counter + s->index.base()) % RTS_RETARGET_INTERVAL == 0;
	if (t == nullptr || (rethink && !RtsHasLineOfFire(s->x, s->y, t->x, t->y))) {
		Soldier *nt = RtsFindTarget(sq, s, wi);
		if (nt != nullptr && nt != t) {
			/* Aiming at someone new takes a moment. */
			s->cooldown = std::max<uint16_t>(s->cooldown, static_cast<uint16_t>(RTS_AIM_TICKS + RandomRange(RTS_AIM_TICKS)));
			s->burst_left = 0;
		}
		t = nt;
		s->target = t == nullptr ? SoldierID::Invalid() : t->index;
	}

	if (t == nullptr && RtsSoldierShootAtOrder(sq, s, wi)) return;

	if (t == nullptr) {
		s->burst_left = 0;
		/* With nobody to shoot at, keep the soldier at a random point of his reload.
		 * Otherwise the whole squad meets the enemy ready to fire, shoots in one volley,
		 * reloads together, and the fight becomes volleys with long silences between them. */
		if (s->cooldown == 0) s->cooldown = static_cast<uint16_t>(1 + RandomRange(wi.reload + wi.reload_random));
		return;
	}
	if (s->cooldown > 0) return;

	if (RtsFriendInLineOfFire(sq->owner, s, t->x, t->y)) {
		/* Do not shoot through a friend: wait a little and try another target. */
		s->cooldown = RTS_BLOCKED_WAIT_TICKS;
		s->target = SoldierID::Invalid();
		s->burst_left = 0;
		return;
	}

	RtsShoot(sq, s, t->x, t->y, wi);
	RtsAfterShot(s, wi);
}

/**
 * Remove the soldiers killed in this tick, and squads without soldiers.
 * Called once at the end of every tick, so nobody is removed while the squads are being processed.
 */
void RtsRemoveDeadSoldiers()
{
	static std::vector<SoldierID> dead;
	dead.clear();
	for (const Soldier *s : Soldier::Iterate()) {
		if (!s->IsAlive()) dead.push_back(s->index);
	}
	if (dead.empty()) return;

	for (SoldierID id : dead) {
		Soldier *s = Soldier::Get(id);
		Squad *sq = Squad::GetIfValid(s->squad);
		if (sq != nullptr) {
			RtsAddBody(s->x, s->y, s->direction, sq->owner, 0);
			std::erase(sq->soldiers, id);
			/* Close the gap in the formation. */
			for (uint i = 0; i < sq->soldiers.size(); i++) {
				Soldier::Get(sq->soldiers[i])->slot = static_cast<uint8_t>(i);
			}
		}
		delete s;
		if (sq != nullptr && sq->soldiers.empty()) {
			RtsOnSquadOrderChanged(sq);
			delete sq;
		}
	}

	/* Forget targets that died. */
	for (Soldier *s : Soldier::Iterate()) {
		if (s->target != SoldierID::Invalid() && !Soldier::IsValidID(s->target)) s->target = SoldierID::Invalid();
	}
}

/**
 * Carry out an order to shoot at a civilian or a house: walk until the target is in range and
 * a soldier can see it, then stand and shoot. The order ends when the target is dead, hidden or collapsed.
 * Fighting enemy soldiers comes first.
 * @param sq The squad.
 */
void RtsSquadFollowFireOrder(Squad *sq)
{
	if (sq->fire_civ == CivilianID::Invalid() && sq->fire_tile == INVALID_TILE) return;

	int32_t ax, ay;
	if (!RtsGetFireOrderPoint(sq, sq->x, sq->y, ax, ay)) {
		RtsOnSquadOrderChanged(sq);
		sq->fire_civ = CivilianID::Invalid();
		sq->fire_tile = INVALID_TILE;
		RtsOnSquadOrderChanged(sq);
		return;
	}
	if (Squad::IsValidID(sq->enemy)) return;

	if (sq->state == SquadState::Idle) sq->facing = RtsTurnTowards(sq->facing, ax - sq->x, ay - sq->y);
	if ((TimerGameTick::counter + sq->index.base()) % RTS_FIRE_ORDER_THINK_INTERVAL != 0) return;

	/* Close enough, and at least half of the soldiers can see the target: stand and shoot.
	 * A person is a small target, so the squad comes closer than to a house. */
	const RtsWeaponInfo &wi = RtsGetWeaponInfo(sq->weapon);
	const int64_t stop_range = static_cast<int64_t>(wi.range) * (sq->fire_civ != CivilianID::Invalid() ? 2 : 3) / 4;
	const int64_t range2 = static_cast<int64_t>(wi.range) * wi.range;
	const TileIndex goal = RtsTileAt(ax, ay);
	const bool close = DistanceMax(goal, sq->GetTile()) <= 1;
	if (RtsDistanceSquared(sq->x, sq->y, ax, ay) <= stop_range * stop_range) {
		uint alive = 0;
		uint see = 0;
		for (SoldierID id : sq->soldiers) {
			const Soldier *s = Soldier::Get(id);
			if (!s->IsAlive()) continue;
			alive++;
			int32_t sx, sy;
			RtsGetFireOrderPoint(sq, s->x, s->y, sx, sy);
			if (RtsDistanceSquared(s->x, s->y, sx, sy) <= range2 && RtsHasLineOfFire(s->x, s->y, sx, sy)) see++;
		}
		if (see > 0 && (see * 2 >= alive || close)) {
			if (sq->state != SquadState::Idle) sq->Stop();
			return;
		}
	}

	/* Walk towards the target, following a civilian who runs away. Right next to it there is no better place. */
	bool replan;
	if (sq->state == SquadState::Idle) {
		replan = !close;
	} else {
		replan = sq->state == SquadState::Moving && DistanceMax(goal, sq->dest) > 1;
	}
	if (!replan) return;

	RtsOnSquadOrderChanged(sq);
	sq->dest = goal;
	sq->path.clear();
	sq->path_pos = 0;
	sq->state = SquadState::NeedPath;
	RtsOnSquadOrderChanged(sq);
}
