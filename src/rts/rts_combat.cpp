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
 *  - a bullet that hits nothing falls to the ground after 5/4 of the range of the weapon;
 *  - explosive shells and rockets blow up where they land and hurt everybody near, less in cover;
 *  - the armour of a vehicle takes a part of the damage or all of it, depending on the side that is hit;
 *  - a bullet that would hit a soldier in cover may hit the cover instead (see rts_cover.cpp).
 * The shells of the artillery fly over all that and only explode where they land (see rts_artillery.cpp).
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
#include "../house.h"
#include "../landscape.h"
#include "../map_func.h"
#include "../newgrf_house.h"
#include "../news_func.h"
#include "../settings_type.h"
#include "../strings_func.h"
#include "../tile_map.h"
#include "../train.h"
#include "../town.h"
#include "../tree_map.h"
#include "../vehicle_base.h"
#include "../vehicle_func.h"
#include "../viewport_func.h"
#include "../window_func.h"
#include "../timer/timer_game_tick.h"
#include "rts_artillery.h"
#include "rts_building.h"
#include "rts_civilian.h"
#include "rts_combat.h"
#include "rts_cover.h"
#include "rts_effects.h"
#include "rts_gui.h"
#include "rts_pathfind.h"
#include "rts_ride.h"
#include "rts_sound.h"
#include "rts_unit.h"
#include "rts_train.h"
#include "rts_vehicle.h"
#include "rts_ways.h"

#include "table/strings.h"

#include "../safeguards.h"

/** The weapons, in the order of #RtsWeapon. See rts/README or the brief for the balance. */
static const RtsWeaponInfo _rts_weapons[] = {
	/* name        range                    burst gap reload random dmg_min dmg_max spread moving_spread penetration splash_radius splash_damage sound */
	{ "rifle",    7 * RTS_TILE_UNITS,       1,    0,  50,    40,     15,     25,     105,   250,         10,           0,            0, RtsSound::Rifle },
	{ "smg",      4 * RTS_TILE_UNITS,       4,    4,  60,    40,      3,      7,     150,   210,          6,           0,            0, RtsSound::Smg },
	{ "mg",       9 * RTS_TILE_UNITS,       8,    3, 100,    60,      4,      7,     180,   650,         12,           0,            0, RtsSound::MachineGun },
	{ "at",       5 * RTS_TILE_UNITS,       1,    0, 190,   100,    150,    190,     130,   500,        130,         128,           70, RtsSound::Rocket },
	{ "engineer", 4 * RTS_TILE_UNITS,       2,    8,  80,    40,      5,      9,     170,   300,          6,           0,            0, RtsSound::Pistol },
	{ "tank gun", 10 * RTS_TILE_UNITS,      1,    0, 200,    60,    170,    230,      60,   260,        100,         208,          100, RtsSound::TankGun },
	{ "vehicle mg", 8 * RTS_TILE_UNITS,    10,    3,  45,    30,      5,      8,     140,   350,         12,           0,            0, RtsSound::MachineGun },
	/* Artillery: the spread is the largest error along each axis, and the last number the shortest range. */
	{ "howitzer", 28 * RTS_TILE_UNITS,      1,    0, 260,    60,    190,    250,     110,     0,         70,         300,           85, RtsSound::Howitzer, 6 * RTS_TILE_UNITS },
	{ "sp howitzer", 22 * RTS_TILE_UNITS,   1,    0, 300,    60,    190,    250,     110,     0,         70,         300,           85, RtsSound::Howitzer, 5 * RTS_TILE_UNITS },
	{ "train howitzer", 28 * RTS_TILE_UNITS, 1,   0, 240,    60,    190,    250,     110,     0,         70,         300,           85, RtsSound::Howitzer, 5 * RTS_TILE_UNITS },
};
static_assert(std::size(_rts_weapons) == to_underlying(RtsWeapon::End));

/** A bullet passing closer than this to the centre of a soldier hits him (RTS units, 1.75 world pixels). */
static constexpr int RTS_HIT_RADIUS = 28;
/** Soldiers do not shoot when a soldier of their own side is this close to the line of fire. */
static constexpr int RTS_FRIEND_CLEARANCE = 40;
/** Step when following the flight of a bullet, in RTS units (2 world pixels). */
static constexpr int RTS_BULLET_STEP = 32;
/** Height above the ground at which bullets fly, in world pixels. */
static constexpr int RTS_BULLET_HEIGHT = 6;
/** A bullet stopped by the cover of a soldier hits this far in front of him (RTS units, 3 world pixels); only for the picture. */
static constexpr int RTS_COVER_IMPACT_OFFSET = 48;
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

/** The militia aims this much worse than trained soldiers, in percent of their aiming error. */
static constexpr int RTS_MILITIA_SPREAD_PERCENT = 150;

/** How far the explosion of a destroyed vehicle hurts people, in RTS units. */
static constexpr int RTS_VEHICLE_BLAST_RADIUS = 288;
/** Damage in the middle of that explosion. */
static constexpr uint RTS_VEHICLE_BLAST_DAMAGE = 90;
/** Least damage of a soldier who jumps out of a destroyed carrier. */
static constexpr uint RTS_BAIL_OUT_DAMAGE_MIN = 20;
/** Most damage of a soldier who jumps out of a destroyed carrier: he may die. */
static constexpr uint RTS_BAIL_OUT_DAMAGE_MAX = 110;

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
	for (uint i = 0; i < to_underlying(RtsWeapon::InfantryEnd); i++) {
		std::string_view w = _rts_weapons[i].name;
		if (name == w || (name.size() == 1 && name[0] == w[0])) return static_cast<RtsWeapon>(i);
	}
	if (name == "engineers") return RtsWeapon::Engineer;
	if (name == "rifles") return RtsWeapon::Rifle;
	if (name == "machinegun") return RtsWeapon::MachineGun;
	if (name == "launcher" || name == "bazooka") return RtsWeapon::Launcher;
	return std::nullopt;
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
		RtsAddCollapse(ruin);
	}
	RtsPlaySound(RtsSound::Collapse, TileX(north) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2, TileY(north) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2, shooter == _local_company);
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
	if (RtsIsArmouredCar(v)) return false; // It is hit like a unit.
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
	const int wz = RtsGroundPixelZ(wx, wy) + RTS_BULLET_HEIGHT;

	/* The order of the vehicles on a tile is not the same everywhere: take the lowest index. */
	Vehicle *best = nullptr;
	for (Vehicle *v : VehiclesOnTile(tile)) {
		if (!RtsCanShootVehicle(v)) continue;
		/* The bounds are only a drawing cache: a dedicated server never fills them in, and clients may be behind. */
		v->UpdateDeltaXY();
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
 * A vehicle is destroyed by gunfire, or together with the road or track below it.
 * @param v The front of the vehicle.
 */
void RtsDestroyVehicle(Vehicle *v)
{
	uint victims = v->Crash();
	/* The wreck blocks the track, like after a collision: Crash() cleared the reservation. */
	if (v->type == VehicleType::Train) Train::From(v)->ReserveTrackUnderConsist();
	AddTileNewsItem(GetEncodedString(STR_NEWS_RTS_VEHICLE_DESTROYED, victims),
		v->owner == _local_company ? NewsType::Accident : NewsType::AccidentOther, v->tile);
	RtsAddImpact(RtsEffectType::BigExplosion, v->x_pos * RTS_SUBPIXELS, v->y_pos * RTS_SUBPIXELS, 0);
	RtsPlaySound(RtsSound::BigExplosion, v->x_pos * RTS_SUBPIXELS, v->y_pos * RTS_SUBPIXELS, v->owner == _local_company);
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
 * Was a squad ordered to shoot at a road, track or bridge?
 * @param sq The squad.
 * @return \c true if so.
 */
static bool RtsIsFireOrderWay(const Squad *sq)
{
	return sq->fire_tile != INVALID_TILE && RtsGetWayTile(sq->fire_tile) == sq->fire_tile;
}

/**
 * Where to aim when a squad was ordered to shoot at a civilian, a house, or a road, track or bridge.
 * At a building, everybody aims at the point of its walls closest to him, so a soldier next to the house can always hit it.
 * @param sq The squad.
 * @param from_x X of the soldier (or the squad) who aims, in RTS units.
 * @param from_y Y of the soldier (or the squad) who aims, in RTS units.
 * @param[out] x X of the point in RTS units.
 * @param[out] y Y of the point in RTS units.
 * @return \c false if there is no such order, or its target is gone (dead, hidden, collapsed).
 */
bool RtsGetFireOrderPoint(const Squad *sq, int32_t from_x, int32_t from_y, int32_t &x, int32_t &y)
{
	if (sq->fire_civ != CivilianID::Invalid()) {
		const Civilian *c = Civilian::GetIfValid(sq->fire_civ);
		if (c == nullptr || !c->IsVisible()) return false;
		x = c->x;
		y = c->y;
		return true;
	}

	if (sq->fire_tile == INVALID_TILE) return false;
	const TileIndex north = sq->fire_tile;
	if (RtsIsFireOrderWay(sq)) {
		/* A road, track or bridge. The order ends when it is broken. */
		if (RtsIsWayBroken(north)) return false;
		const Point pt = RtsGetWayPoint(north, from_x, from_y);
		x = pt.x;
		y = pt.y;
		return true;
	}
	int size_x;
	int size_y;
	if (IsTileType(north, TileType::House)) {
		if (RtsHouseNorthTile(north) != north) return false; // Another house was built there.

		const HouseSpec *hs = HouseSpec::Get(GetHouseType(north));
		size_x = hs->building_flags.Any(BUILDING_2_TILES_X) ? 2 : 1;
		size_y = hs->building_flags.Any(BUILDING_2_TILES_Y) ? 2 : 1;
	} else {
		/* A military building of the enemy. The order ends when it is captured. */
		const RtsBuilding *b = RtsGetBuildingAt(north);
		if (b == nullptr || b->tile != north || !RtsAreEnemies(sq->owner, b->GetOwner())) return false;
		size_x = size_y = b->GetInfo().size;
	}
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

/**
 * Can a weapon damage a kind of unit, at least from behind?
 * @param wi The weapon.
 * @param type The kind of unit.
 * @return \c true if it can.
 */
static bool RtsCanHurt(const RtsWeaponInfo &wi, RtsUnitType type)
{
	return type == RtsUnitType::Infantry || wi.penetration > RtsGetVehicleInfo(type).armour_rear;
}

/**
 * Can a squad or vehicle damage a kind of unit with one of its weapons?
 * @param sq The squad.
 * @param type The kind of unit.
 * @return \c true if it can.
 */
bool RtsCanHurtUnit(const Squad *sq, RtsUnitType type)
{
	/* The second weapon of a vehicle is never stronger than the main one. */
	return RtsCanHurt(RtsGetHeavyWeapon(sq), type);
}

/**
 * Get the strongest weapon of a squad: what it can carry out orders to shoot with.
 * Only trains have a different one than Squad::weapon, if they have guns.
 * @param sq The squad.
 * @return The weapon.
 */
const RtsWeaponInfo &RtsGetHeavyWeapon(const Squad *sq)
{
	if (sq->type == RtsUnitType::Train) {
		for (SoldierID id : sq->soldiers) {
			if (Soldier::Get(id)->type == RtsUnitType::TrainGun) return RtsGetWeaponInfo(RtsWeapon::TrainHowitzer);
		}
	}
	return RtsGetWeaponInfo(sq->weapon);
}

/**
 * How little a squad likes to fight a kind of unit: a factor on the squared distance when it chooses an enemy.
 * Weapons against vehicles look for vehicles first, and nobody shoots at armour he cannot pierce while there is something else.
 * @param sq The squad.
 * @param type The kind of the enemy.
 * @return The factor, 1 for a good target.
 */
int RtsTargetReluctance(const Squad *sq, RtsUnitType type)
{
	const RtsWeaponInfo &wi = RtsGetWeaponInfo(sq->weapon);
	if (!RtsCanHurt(wi, type)) return 64;
	return wi.IsExplosive() == (type != RtsUnitType::Infantry) ? 1 : 4;
}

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
 * @param explosive Is it a shell or a rocket? Trees do not stop those.
 * @return What the bullet hit.
 */
static RtsBulletHit RtsTraceBullet(const Soldier *shooter, int64_t vx, int64_t vy, int64_t max_dist, bool explosive)
{
	RtsBulletHit hit;
	hit.dist = max_dist;
	const int32_t sx = shooter->x;
	const int32_t sy = shooter->y;

	/* The nearest soldier on the line, of any side. */
	for (Soldier *o : Soldier::Iterate()) {
		if (o == shooter || !o->IsOnMap()) continue;
		if ((o->in_bunker || o->IsVehicle()) && o->squad == shooter->squad) continue; // Everybody has his own slit, and the guns of a train fire over its other cars.
		const int64_t px = o->x - sx;
		const int64_t py = o->y - sy;
		const int64_t along = (px * vx + py * vy) / 1024;
		if (along <= RTS_SUBPIXELS || along >= hit.dist) continue;
		if (std::abs(px * vy - py * vx) / 1024 >= (o->IsVehicle() ? RtsGetVehicleInfo(o->type).radius : RTS_HIT_RADIUS)) continue;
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
	/* Where the bullet would stop: at the soldier it hits, or at the end of its flight. */
	const int32_t ex = sx + static_cast<int32_t>(vx * hit.dist / 1024);
	const int32_t ey = sy + static_cast<int32_t>(vy * hit.dist / 1024);
	const Soldier *victim = hit.soldier;
	const TileIndex victim_tile = victim != nullptr ? victim->GetTile() : INVALID_TILE;
	/* The cover of the shooter does not spoil his shot. The cover of the victim is rolled for by the caller. */
	const TileIndex victim_bunker = victim != nullptr && victim->in_bunker ? victim_tile : INVALID_TILE;
	auto passes = [&](TileIndex tile) {
		if (tile == victim_bunker) return true;
		if (RtsMayPassHuggedTile(sx, sy, tile, sx, sy, ex, ey)) return true;
		return victim != nullptr && RtsMayPassHuggedTile(victim->x, victim->y, tile, sx, sy, ex, ey);
	};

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
				case RtsTileCover::House:
					if (!passes(tile)) return { RtsBulletHit::Kind::House, d, nullptr, nullptr, tile };
					break;
				case RtsTileCover::Solid:
					if (!passes(tile)) return { RtsBulletHit::Kind::Solid, d, nullptr, nullptr, tile };
					break;
				case RtsTileCover::Trees:
					/* The trees of the shooter's own tile do not stop his bullets; those of the victim's tile are his cover. */
					if (!explosive && tile != start_tile && tile != victim_tile && !passes(tile) && RandomRange(1024) < GetTreeCount(tile) * RTS_TREE_STOP_CHANCE) {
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
			if (f == s || !f->IsOnMap() || ((f->in_bunker || f->IsVehicle()) && f->squad == s->squad)) continue; // The guns of a train fire over its other cars.
			const int64_t px = f->x - s->x;
			const int64_t py = f->y - s->y;
			const int64_t along = px * dx + py * dy;
			if (along <= 0 || along >= len * len) continue;
			const int clearance = f->IsVehicle() ? RtsGetVehicleInfo(f->type).radius + RTS_FRIEND_CLEARANCE - RTS_HIT_RADIUS : RTS_FRIEND_CLEARANCE;
			if (std::abs(px * dy - py * dx) < clearance * len) return true;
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
		if (!RtsCanBeShotAt(enemy) || !RtsCanHurt(wi, enemy->type)) return;
		for (SoldierID id : enemy->soldiers) {
			Soldier *e = Soldier::Get(id);
			if (RtsCanBeShotAt(e) && RtsDistanceSquared(s->x, s->y, e->x, e->y) <= range2) candidates.push_back(e);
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
	if (t == nullptr || !RtsCanBeShotAt(t)) return false;
	const Squad *tsq = Squad::GetIfValid(t->squad);
	return tsq != nullptr && RtsAreEnemies(sq->owner, tsq->owner);
}

/**
 * An explosion hurts the people near it, less the farther away they are and the better their cover.
 * Thin armour takes most of it, thick armour all of it.
 * @param x X of the explosion in RTS units.
 * @param y Y of the explosion in RTS units.
 * @param radius How far it reaches, in RTS units.
 * @param damage Damage in the middle.
 * @param shooter Whose explosion it is, or INVALID_OWNER.
 * @param aim_civ The civilian that was shot at on purpose.
 * @param spare A vehicle that is not hurt: it was hit directly already.
 */
void RtsExplode(int32_t x, int32_t y, int radius, uint damage, Owner shooter, CivilianID aim_civ, const Soldier *spare)
{
	const int64_t radius2 = static_cast<int64_t>(radius) * radius;
	auto damage_at = [&](int32_t px, int32_t py) -> uint {
		const int64_t d2 = RtsDistanceSquared(x, y, px, py);
		if (d2 >= radius2) return 0;
		return static_cast<uint>(damage * (radius - static_cast<int64_t>(RtsIntSqrt(static_cast<uint64_t>(d2)))) / radius);
	};

	for (Soldier *s : Soldier::Iterate()) {
		if (!s->IsOnMap() || s == spare) continue;
		uint loss = damage_at(s->x, s->y);
		if (loss == 0) continue;
		if (s->IsVehicle()) {
			if (RtsGetVehicleInfo(s->type).crushes) continue;
			loss /= 4;
		} else {
			loss = loss * (100 - RtsCoverMissChance(RtsGetCover(s->x, s->y, x, y).cover)) / 100;
			RtsAddImpact(RtsEffectType::BloodSpurt, s->x, s->y, 0);
		}
		RtsLoseHp(s, loss);
	}
	for (Civilian *c : Civilian::Iterate()) {
		if (!c->IsVisible()) continue;
		const uint loss = damage_at(c->x, c->y);
		if (loss > 0) RtsHitCivilian(c, loss, shooter, c->index == aim_civ, x, y);
	}
}

/**
 * Is a soldier of the own side so close to a point that an explosion there would hurt him?
 * @param owner The side.
 * @param x X of the point in RTS units.
 * @param y Y of the point in RTS units.
 * @param radius How far the explosion reaches, in RTS units.
 * @return \c true if there is somebody.
 */
static bool RtsFriendNearPoint(Owner owner, int32_t x, int32_t y, int radius)
{
	for (const Squad *sq : Squad::Iterate()) {
		if (sq->owner != owner || sq->IsVehicle() || sq->IsInside()) continue;
		for (SoldierID id : sq->soldiers) {
			const Soldier *f = Soldier::Get(id);
			if (f->IsAlive() && RtsDistanceSquared(f->x, f->y, x, y) < static_cast<int64_t>(radius) * radius) return true;
		}
	}
	return false;
}

/**
 * Where bullets leave the weapon: at the end of the barrel of a vehicle. Only for the picture.
 * @param s The shooter.
 * @return The point in RTS units.
 */
Point RtsMuzzle(const Soldier *s)
{
	if (!s->IsVehicle()) return { s->x, s->y };
	const RtsVehicleInfo &vi = RtsGetVehicleInfo(s->type);
	const Point hull = RtsDirectionVector(s->direction);
	const Point turret = RtsDirectionVector(s->turret);
	return { s->x + (hull.x * vi.turret_offset + turret.x * vi.barrel) / 256, s->y + (hull.y * vi.turret_offset + turret.y * vi.barrel) / 256 };
}

/**
 * A shell or rocket explodes: it damages the road, track or bridge below it.
 * @param sq The shooter's squad.
 * @param tx X of the target in RTS units.
 * @param ty Y of the target in RTS units.
 * @param x X of the explosion in RTS units.
 * @param y Y of the explosion in RTS units.
 * @param damage The damage.
 */
static void RtsHitWay(const Squad *sq, int32_t tx, int32_t ty, int32_t x, int32_t y, uint damage)
{
	/* Close to the point the squad aims at is good enough. Shots at a bridge high above the land hit it too. */
	if (RtsIsFireOrderWay(sq) && !Squad::IsValidID(sq->enemy) && RtsDistanceSquared(tx, ty, x, y) <= static_cast<int64_t>(RTS_TILE_UNITS) * RTS_TILE_UNITS) {
		RtsDamageWay(sq->fire_tile, damage, sq->owner, true);
		return;
	}
	RtsDamageWay(RtsTileAt(x, y), damage, sq->owner, false);
}

/**
 * Fire one bullet, shell or rocket at a point.
 * @param sq The shooter's squad.
 * @param s The shooter.
 * @param tx X of the target in RTS units.
 * @param ty Y of the target in RTS units.
 * @param wi The shooter's weapon.
 * @param at_solid Is the target a vehicle or a building? Shells aimed at people blow up on the ground next to them.
 */
static void RtsShoot(const Squad *sq, Soldier *s, int32_t tx, int32_t ty, const RtsWeaponInfo &wi, bool at_solid)
{
	const int64_t dx = tx - s->x;
	const int64_t dy = ty - s->y;
	const int64_t len = std::max<int64_t>(1, RtsIntSqrt(static_cast<uint64_t>(dx * dx + dy * dy)));

	/* Aiming error: the sum of two random numbers, so small errors are more common than large ones. */
	int spread = s->moving ? wi.moving_spread : wi.spread;
	if (sq->owner == RTS_MILITIA_OWNER) spread = spread * RTS_MILITIA_SPREAD_PERCENT / 100;
	const int err = (static_cast<int>(RandomRange(2 * spread + 1)) - spread + static_cast<int>(RandomRange(2 * spread + 1)) - spread) / 2;

	/* Direction of the flight with a length of 1024, turned sideways by the error. */
	const int64_t ux = dx * 1024 / len;
	const int64_t uy = dy * 1024 / len;
	int64_t vx = ux - uy * err / 1024;
	int64_t vy = uy + ux * err / 1024;
	const int64_t vlen = std::max<int64_t>(1, RtsIntSqrt(static_cast<uint64_t>(vx * vx + vy * vy)));
	vx = vx * 1024 / vlen;
	vy = vy * 1024 / vlen;

	int64_t max_dist = static_cast<int64_t>(wi.range) * 5 / 4;
	if (wi.IsExplosive()) {
		if (at_solid) {
			max_dist = len + RTS_TILE_UNITS;
		} else {
			/* Lands a bit short or far, up to 1/12 of the distance. */
			const int miss = static_cast<int>(len / 12);
			max_dist = std::max<int64_t>(RTS_BULLET_STEP, len + static_cast<int>(RandomRange(2 * miss + 1)) - miss);
		}
	}

	RtsBulletHit hit = RtsTraceBullet(s, vx, vy, max_dist, wi.IsExplosive());
	if (hit.kind == RtsBulletHit::Kind::Soldier && !hit.soldier->IsVehicle()) {
		/* A soldier in cover: the bullet may hit the cover instead. */
		const RtsCoverInfo ci = RtsGetCover(hit.soldier->x, hit.soldier->y, s->x, s->y);
		if (ci.cover != RtsCover::None && RandomRange(100) < RtsCoverMissChance(ci.cover)) {
			switch (ci.cover) {
				case RtsCover::Bunker:
				case RtsCover::Building:
					hit.kind = ci.tile != INVALID_TILE && RtsGetTileCover(ci.tile) == RtsTileCover::House ? RtsBulletHit::Kind::House : RtsBulletHit::Kind::Solid;
					hit.tile = ci.tile;
					break;
				case RtsCover::Trees: hit.kind = RtsBulletHit::Kind::Trees; break;
				default: hit.kind = RtsBulletHit::Kind::Ground; break; // The parapet of the trench.
			}
			hit.soldier = nullptr;
			hit.dist = std::max<int64_t>(0, hit.dist - RTS_COVER_IMPACT_OFFSET);
		}
	}
	const uint damage = wi.damage_min + RandomRange(wi.damage_max - wi.damage_min + 1);

	const int32_t ex = s->x + static_cast<int32_t>(vx * hit.dist / 1024);
	const int32_t ey = s->y + static_cast<int32_t>(vy * hit.dist / 1024);
	const uint16_t travel = RtsBulletTravelTicks(hit.dist);

	/* Is it a fight of the player of this computer? Only for the sounds. */
	const Soldier *target = Soldier::GetIfValid(s->target);
	const Squad *target_squad = target == nullptr ? nullptr : Squad::GetIfValid(target->squad);
	const bool own = sq->owner == _local_company || (target_squad != nullptr && target_squad->owner == _local_company);
	auto hit_sound = [&](RtsSound sound) {
		if (!wi.IsExplosive()) RtsPlaySound(sound, ex, ey, own, travel); // Else the explosion below.
	};

	switch (hit.kind) {
		case RtsBulletHit::Kind::Soldier:
			if (hit.soldier->IsVehicle()) {
				const bool pierced = RtsHitVehicleUnit(hit.soldier, damage, wi.penetration, s->x, s->y);
				RtsAddImpact(RtsEffectType::Spark, ex, ey, travel);
				hit_sound(RtsSound::HitMetal);
				if (wi.IsExplosive() && !pierced) RtsPlaySound(RtsSound::HitArmour, ex, ey, own, travel);
				break;
			}
			if (wi.IsExplosive()) break; // The explosion below.
			hit.soldier->hp = static_cast<uint16_t>(hit.soldier->hp > damage ? hit.soldier->hp - damage : 0);
			hit.soldier->MarkDirty(); // Health bar.
			RtsAddImpact(RtsEffectType::BloodSpurt, hit.soldier->x, hit.soldier->y, travel);
			hit_sound(RtsSound::HitBody);
			break;

		case RtsBulletHit::Kind::Civilian:
			if (wi.IsExplosive()) break;
			RtsAddImpact(RtsEffectType::BloodSpurt, hit.civilian->x, hit.civilian->y, travel);
			hit_sound(RtsSound::HitBody);
			RtsHitCivilian(hit.civilian, damage, sq->owner, hit.civilian->index == sq->fire_civ, s->x, s->y);
			break;

		case RtsBulletHit::Kind::House:
			RtsDamageHouse(hit.tile, damage, sq->owner, RtsIsFireOrderHouse(sq, hit.tile));
			RtsAddImpact(RtsEffectType::Spark, ex, ey, travel);
			hit_sound(RtsSound::HitWall);
			break;

		case RtsBulletHit::Kind::Solid:
			if (hit.tile != INVALID_TILE) RtsDamageBuilding(hit.tile, damage, wi.penetration);
			RtsAddImpact(RtsEffectType::Spark, ex, ey, travel);
			hit_sound(RtsSound::HitWall);
			break;

		case RtsBulletHit::Kind::Vehicle:
			RtsDamageVehicle(hit.vehicle, damage);
			RtsAddImpact(RtsEffectType::Spark, ex, ey, travel);
			hit_sound(RtsSound::HitMetal);
			break;

		case RtsBulletHit::Kind::Trees:
		case RtsBulletHit::Kind::Ground:
			RtsAddImpact(RtsEffectType::Dust, ex, ey, travel);
			hit_sound(RtsSound::HitGround);
			break;
	}

	if (wi.IsExplosive()) {
		const Soldier *direct = hit.kind == RtsBulletHit::Kind::Soldier && hit.soldier->IsVehicle() ? hit.soldier : nullptr;
		/* On the outside of the vehicle, not in its middle. */
		const int64_t blast = direct == nullptr ? hit.dist : std::max<int64_t>(0, hit.dist - RtsGetVehicleInfo(direct->type).radius);
		const int32_t bx = s->x + static_cast<int32_t>(vx * blast / 1024);
		const int32_t by = s->y + static_cast<int32_t>(vy * blast / 1024);
		RtsExplode(bx, by, wi.splash_radius, wi.splash_damage, sq->owner, sq->fire_civ, direct);
		RtsHitWay(sq, tx, ty, bx, by, direct == nullptr ? damage : damage / 2);
		RtsAddImpact(RtsEffectType::Explosion, bx, by, travel);
		RtsPlaySound(RtsSound::Explosion, bx, by, own, travel);
	}

	const Point muzzle = RtsMuzzle(s);
	RtsAddTracer(muzzle.x, muzzle.y, ex, ey);
	RtsPlaySound(wi.sound, s->x, s->y, own);
	if (s->IsVehicle()) RtsAddImpact(wi.IsExplosive() ? RtsEffectType::GunFlash : RtsEffectType::Spark, muzzle.x, muzzle.y, 0);
	RtsCiviliansHearShot(s->x, s->y, ex, ey);
	s->aim_dir = RtsVectorToDirection(dx, dy) == Direction::Invalid ? s->direction : RtsVectorToDirection(dx, dy);
	s->fire_anim = 6;
	s->MarkDirty();
}

/**
 * A shell of the artillery lands: it hits what stands there, and explodes.
 * @param shell The shell.
 * @param own Is it a fight of the player of this computer? Only for the sounds.
 */
void RtsShellLands(const RtsShell &shell, bool own)
{
	const RtsWeaponInfo &wi = RtsGetWeaponInfo(shell.weapon);
	const uint damage = wi.damage_min + RandomRange(wi.damage_max - wi.damage_min + 1);
	const TileIndex tile = RtsTileAt(shell.x, shell.y);

	/* Right on a military vehicle: the closest one, if there are more. */
	Soldier *direct = nullptr;
	int64_t best = INT64_MAX;
	for (Soldier *s : Soldier::Iterate()) {
		if (!s->IsVehicle() || !s->IsOnMap()) continue;
		const int64_t radius = RtsGetVehicleInfo(s->type).radius;
		const int64_t d2 = RtsDistanceSquared(s->x, s->y, shell.x, shell.y);
		if (d2 > radius * radius || d2 >= best) continue;
		direct = s;
		best = d2;
	}
	if (direct != nullptr) {
		if (!RtsHitVehicleUnit(direct, damage, wi.penetration, shell.from_x, shell.from_y)) RtsPlaySound(RtsSound::HitArmour, shell.x, shell.y, own);
	} else if (Vehicle *v = RtsVehicleAt(tile, shell.x, shell.y); v != nullptr) {
		RtsDamageVehicle(v, damage);
	}

	RtsDamageHouse(tile, damage, shell.owner, shell.order != INVALID_TILE && IsTileType(tile, TileType::House) && RtsHouseNorthTile(tile) == shell.order);
	RtsDamageBuilding(tile, damage, wi.penetration);
	/* Shells at a bridge that land next to it count as well, else it would hardly ever be hit. */
	if (shell.order != INVALID_TILE && RtsGetWayTile(shell.order) == shell.order) {
		const Point way = RtsGetWayPoint(shell.order, shell.x, shell.y);
		const bool hit = RtsDistanceSquared(way.x, way.y, shell.x, shell.y) <= static_cast<int64_t>(RTS_TILE_UNITS) * RTS_TILE_UNITS;
		RtsDamageWay(hit ? shell.order : tile, damage, shell.owner, hit);
	} else {
		RtsDamageWay(tile, damage, shell.owner, false);
	}

	RtsExplode(shell.x, shell.y, wi.splash_radius, wi.splash_damage, shell.owner, CivilianID::Invalid(), direct);
	RtsCiviliansHearShot(shell.x, shell.y, shell.x, shell.y);
	RtsAddImpact(RtsEffectType::Explosion, shell.x, shell.y, 0);
	RtsPlaySound(RtsSound::Explosion, shell.x, shell.y, own);
}

/**
 * Count a shot: the next shot of the burst comes soon, after the burst the weapon is reloaded.
 * @param[in,out] burst_left Shots left in the burst.
 * @param[out] cooldown Ticks until the next shot.
 * @param wi The weapon.
 */
static void RtsAfterShot(uint8_t &burst_left, uint16_t &cooldown, const RtsWeaponInfo &wi)
{
	if (burst_left == 0) burst_left = wi.burst;
	burst_left--;
	if (burst_left > 0) {
		cooldown = wi.burst_gap;
	} else {
		cooldown = static_cast<uint16_t>(wi.reload + RandomRange(wi.reload_random + 1));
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

	RtsShoot(sq, s, ax, ay, wi, sq->fire_civ == CivilianID::Invalid() && !RtsIsFireOrderWay(sq));
	RtsAfterShot(s->burst_left, s->cooldown, wi);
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
	/* There can be a lot of militia: without an enemy squad near them they only look around now and then. */
	const bool search = t == nullptr && (rethink || sq->owner != RTS_MILITIA_OWNER || Squad::IsValidID(sq->enemy));
	if (search || (t != nullptr && rethink && !RtsHasLineOfFire(s->x, s->y, t->x, t->y))) {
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

	if (RtsFriendInLineOfFire(sq->owner, s, t->x, t->y) || (wi.IsExplosive() && RtsFriendNearPoint(sq->owner, t->x, t->y, wi.splash_radius))) {
		/* Do not shoot through a friend (or blow him up): wait a little and try another target. */
		s->cooldown = RTS_BLOCKED_WAIT_TICKS;
		s->target = SoldierID::Invalid();
		s->burst_left = 0;
		return;
	}

	RtsShoot(sq, s, t->x, t->y, wi, t->IsVehicle() || t->seated);
	RtsAfterShot(s->burst_left, s->cooldown, wi);
}

/**
 * Run the fighting of a vehicle for one tick: choose a target, turn the turret to it and shoot with every weapon that is of use.
 * Called after the vehicle moved in this tick.
 * @param sq The vehicle.
 * @param v Its only member.
 */
void RtsVehicleCombatTick(Squad *sq, Soldier *v)
{
	const RtsVehicleInfo &vi = RtsGetVehicleInfo(v->type); // Not Squad::type: this may be a car of a train.
	const RtsWeaponInfo &wi = RtsGetWeaponInfo(vi.weapon);
	if (v->fire_anim > 0) v->fire_anim--;
	if (v->cooldown > 0) v->cooldown--;
	if (v->second_cooldown > 0) v->second_cooldown--;
	if (v->turret_wait > 0) v->turret_wait--;

	Soldier *t = RtsSoldierHasEnemyTarget(sq, v) ? Soldier::Get(v->target) : nullptr;
	if (t != nullptr && RtsDistanceSquared(v->x, v->y, t->x, t->y) > static_cast<int64_t>(wi.range) * wi.range) t = nullptr;
	/* Now and then: is the target still in sight, and does it still belong to the enemy the vehicle fights? */
	const bool rethink = v->burst_left == 0 && (TimerGameTick::counter + v->index.base()) % RTS_RETARGET_INTERVAL == 0;
	if (t == nullptr || (rethink && ((t->squad != sq->enemy && Squad::IsValidID(sq->enemy)) || !RtsHasLineOfFire(v->x, v->y, t->x, t->y)))) {
		Soldier *nt = RtsFindTarget(sq, v, wi);
		if (nt != nullptr && nt != t) {
			const uint16_t aim = static_cast<uint16_t>(RTS_AIM_TICKS + RandomRange(RTS_AIM_TICKS));
			v->cooldown = std::max(v->cooldown, aim);
			v->second_cooldown = std::max(v->second_cooldown, aim);
			v->burst_left = 0;
			v->second_burst = 0;
		}
		t = nt;
		v->target = t == nullptr ? SoldierID::Invalid() : t->index;
	}

	/* Where to aim: at the enemy, else at what the player ordered to shoot at. */
	int32_t ax = 0;
	int32_t ay = 0;
	bool aiming = false;
	bool at_people = false;
	const bool at_solid = t != nullptr ? t->IsVehicle() || t->seated : sq->fire_civ == CivilianID::Invalid() && !RtsIsFireOrderWay(sq);
	if (t != nullptr) {
		ax = t->x;
		ay = t->y;
		aiming = true;
		at_people = !t->IsVehicle();
	} else if (RtsGetFireOrderPoint(sq, v->x, v->y, ax, ay)) {
		aiming = RtsDistanceSquared(v->x, v->y, ax, ay) <= static_cast<int64_t>(wi.range) * wi.range && RtsHasLineOfFire(v->x, v->y, ax, ay);
		at_people = sq->fire_civ != CivilianID::Invalid();
	}

	/* The turret follows the target, and points ahead without one. */
	const Direction want = aiming ? RtsTurnTowards(v->turret, ax - v->x, ay - v->y) : v->direction;
	if (want != v->turret) {
		if (v->turret_wait == 0) {
			const uint diff = (to_underlying(want) - to_underlying(v->turret)) & 7;
			v->turret = static_cast<Direction>((to_underlying(v->turret) + (diff <= 4 ? 1 : 7)) & 7);
			v->turret_wait = vi.turret_ticks;
		}
		return;
	}
	if (!aiming) {
		v->burst_left = 0;
		v->second_burst = 0;
		return;
	}
	if (v->cooldown > 0 && v->second_cooldown > 0) return;
	if (RtsFriendInLineOfFire(sq->owner, v, ax, ay)) return;

	const int64_t dist2 = RtsDistanceSquared(v->x, v->y, ax, ay);
	/* The gun: not at a single civilian, and not when the shell would hurt own soldiers. */
	if (v->cooldown == 0 && !(wi.IsExplosive() && ((t == nullptr && at_people) || RtsFriendNearPoint(sq->owner, ax, ay, wi.splash_radius)))) {
		RtsShoot(sq, v, ax, ay, wi, at_solid);
		RtsAfterShot(v->burst_left, v->cooldown, wi);
	}
	/* The machine gun next to it: at people, and at vehicles with thin armour. */
	if (vi.second_weapon == RtsWeapon::End || v->second_cooldown > 0) return;
	const RtsWeaponInfo &second = RtsGetWeaponInfo(vi.second_weapon);
	if (dist2 > static_cast<int64_t>(second.range) * second.range) return;
	if (!at_people && (t == nullptr || !RtsCanHurt(second, t->type))) return;
	RtsShoot(sq, v, ax, ay, second, at_solid);
	RtsAfterShot(v->second_burst, v->second_cooldown, second);
}

/**
 * A vehicle is destroyed: it explodes, hurts everybody near, and leaves a wreck. Its passengers jump out, badly hurt.
 * @param sq The vehicle.
 * @param v Its only member.
 */
static void RtsBlowUpVehicle(Squad *sq, const Soldier *v)
{
	RtsAddImpact(RtsEffectType::BigExplosion, v->x, v->y, 0);
	RtsPlaySound(RtsSound::BigExplosion, v->x, v->y, sq->owner == _local_company);
	RtsExplode(v->x, v->y, RTS_VEHICLE_BLAST_RADIUS, RTS_VEHICLE_BLAST_DAMAGE, INVALID_OWNER, CivilianID::Invalid(), v);
	RtsCiviliansHearShot(v->x, v->y, v->x, v->y);
	if (RtsIsTrainCar(v->type)) {
		RtsWreckTrain(sq); // The wrecks are the cars themselves.
	} else if (RtsIsTileWalkable(v->GetTile())) {
		RtsAddWreck(v); // Else it fell from a bridge.
	}
	if (v->type == RtsUnitType::FieldGun) {
		for (const Point &p : RtsGetGunCrew(v)) RtsAddBody(v->x + p.x, v->y + p.y, v->direction, sq->owner, 0);
	}

	std::vector<Squad *> inside;
	for (Squad *passengers : Squad::Iterate()) {
		if (passengers->carrier == sq->index) inside.push_back(passengers);
	}
	RtsLetPassengersOut(sq);
	for (Squad *passengers : inside) {
		for (SoldierID id : passengers->soldiers) {
			Soldier *s = Soldier::Get(id);
			const uint loss = RTS_BAIL_OUT_DAMAGE_MIN + RandomRange(RTS_BAIL_OUT_DAMAGE_MAX - RTS_BAIL_OUT_DAMAGE_MIN + 1);
			s->hp = static_cast<uint16_t>(s->hp > loss ? s->hp - loss : 0);
		}
	}
}

/**
 * Remove the soldiers killed in this tick, and squads without soldiers.
 * Called once at the end of every tick, so nobody is removed while the squads are being processed.
 */
void RtsRemoveDeadSoldiers()
{
	static std::vector<SoldierID> dead;
	dead.clear();
	/* Destroyed vehicles explode and may kill others. Those are appended to the list, so chains of explosions work. */
	auto collect = []() {
		for (const Soldier *s : Soldier::Iterate()) {
			if (!s->IsAlive() && std::ranges::find(dead, s->index) == dead.end()) dead.push_back(s->index);
		}
	};
	collect();
	if (dead.empty()) return;

	for (size_t i = 0; i < dead.size(); i++) {
		const Soldier *v = Soldier::Get(dead[i]);
		Squad *sq = Squad::GetIfValid(v->squad);
		if (!v->IsVehicle() || sq == nullptr) continue;
		RtsBlowUpVehicle(sq, v);
		collect();
	}

	for (SoldierID id : dead) {
		Soldier *s = Soldier::Get(id);
		Squad *sq = Squad::GetIfValid(s->squad);
		if (sq != nullptr) {
			Debug(Facility::Misc, Severity::Debug1, "[rts] tick {}: squad {} ({}, {}) lost {}, {} left", TimerGameTick::counter, sq->index, sq->owner,
				sq->IsVehicle() ? RtsGetVehicleInfo(sq->type).name : RtsGetWeaponInfo(sq->weapon).name, s->IsVehicle() ? "the vehicle" : "a soldier", sq->soldiers.size() - 1);
		}
		if (sq != nullptr && s->IsVehicle()) {
			std::erase(sq->soldiers, id);
		} else if (sq != nullptr) {
			if (RtsIsTileWalkable(s->GetTile())) RtsAddBody(s->x, s->y, s->direction, sq->owner, 0); // Else he fell from a bridge.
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
		sq->need_posts = true; // Back to cover.
		RtsOnSquadOrderChanged(sq);
		return;
	}
	if (Squad::IsValidID(sq->enemy) || sq->IsInBunker()) return;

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

	sq->GoTo(goal);
}
