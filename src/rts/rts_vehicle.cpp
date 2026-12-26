/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_vehicle.cpp Military vehicles of the RTS units: driving, armour, passengers and wrecks.
 *
 * Driving: the hull turns in steps of 45 degrees and the vehicle only drives on when it
 * points roughly where it goes. Tanks flatten trees and run over enemy soldiers and
 * civilians. People see a vehicle coming and step aside; some notice it later than others.
 * Soldiers of the own side are never hurt.
 *
 * Shooting is in rts_combat.cpp, like that of the soldiers.
 *
 * Everything here runs in the game loop on every client: integer maths only, and units
 * are always processed in pool order.
 */

#include "../stdafx.h"
#include "../debug.h"
#include "../direction_func.h"
#include "../landscape.h"
#include "../map_func.h"
#include "../tile_map.h"
#include "../train.h"
#include "../viewport_func.h"
#include "../core/random_func.hpp"
#include "../timer/timer_game_tick.h"
#include "rts_civilian.h"
#include "rts_combat.h"
#include "rts_effects.h"
#include "rts_gui.h"
#include "rts_pathfind.h"
#include "rts_traffic.h"
#include "rts_train.h"
#include "rts_unit.h"
#include "rts_vehicle.h"

#include "../safeguards.h"

/** The vehicles, in the order of #RtsUnitType. The first entry stands for infantry and is not used. */
static const RtsVehicleInfo _rts_vehicles[] = {
	/* name       hp                front side rear radius turn turret offset barrel weapon               second weapon         crushes capacity */
	{ "infantry", RTS_SOLDIER_HP,   0,    0,   0,   28,    1,   1,     0,     0,     RtsWeapon::Rifle,    RtsWeapon::End,       false,  0 },
	{ "tank",     600,              60,   40,  20,  72,    14,  8,     0,     150,   RtsWeapon::TankGun,  RtsWeapon::VehicleMg, true,   0 },
	{ "car",      240,              8,    6,   4,   52,    5,   4,     0,     90,    RtsWeapon::VehicleMg, RtsWeapon::End,      false,  0 },
	{ "apc",      300,              9,    7,   5,   64,    8,   5,     40,    70,    RtsWeapon::VehicleMg, RtsWeapon::End,      false,  RTS_MAX_SQUAD_SIZE },
	/* The guns have no turret: the whole gun turns, the towed one slowly. */
	{ "gun",      200,              4,    0,   0,   56,    24,  1,     0,     110,   RtsWeapon::FieldHowitzer, RtsWeapon::End,  false,  0, 12 * 37, 2 },
	{ "spg",      360,              20,   12,  8,   68,    14,  1,     0,     130,   RtsWeapon::SelfPropelledHowitzer, RtsWeapon::End, false, 0, 2 * 37, 2 },
	/* The cars of an armoured train add their hit points together. Explosions near them do them no harm, only direct hits. */
	{ "train",    400,              30,   30,  30,  64,    1,   1,     0,     0,     RtsWeapon::VehicleMg, RtsWeapon::End,      true,   0 },
	{ "traingun", 250,              30,   30,  30,  64,    1,   12,    0,     130,   RtsWeapon::TrainHowitzer, RtsWeapon::End,  true,   0 },
	{ "trainmg",  250,              30,   30,  30,  64,    1,   5,     0,     80,    RtsWeapon::VehicleMg, RtsWeapon::VehicleMg, true,  0 },
	{ "traintroops", 200,           30,   30,  30,  64,    1,   1,     0,     0,     RtsWeapon::End,      RtsWeapon::End,       true,   RTS_MAX_SQUAD_SIZE },
};
static_assert(std::size(_rts_vehicles) == to_underlying(RtsUnitType::End));

/** A vehicle ignores waypoints closer than this when it decides where to turn (RTS units). */
static constexpr int RTS_WAYPOINT_MIN_DISTANCE = 32;
/** Vehicles keep this much room to a vehicle driving ahead of them (RTS units). */
static constexpr int RTS_FOLLOW_GAP = 64;
/** A squad boards when all its soldiers are this close to the carrier (RTS units). */
static constexpr int RTS_BOARD_DISTANCE = 176;
/** A squad next to its carrier boards after this many ticks, even when a soldier cannot get closer. */
static constexpr uint8_t RTS_BOARD_PATIENCE = 250;
/** How often (in ticks) a squad checks whether the carrier it follows has moved. */
static constexpr uint RTS_BOARD_THINK_INTERVAL = 16;
/** People step this far aside from the path of a vehicle (RTS units). */
static constexpr int RTS_DODGE_STEP = 96;
/** People closer than this to the middle of a driving tank are run over (RTS units, 3 world pixels). */
static constexpr int RTS_CRUSH_RADIUS = 48;
/** Soldiers this close to the edge of a wreck are behind it (RTS units, 5 world pixels). */
static constexpr int RTS_WRECK_HUG = 80;
/** Most wrecks on the map; the oldest disappear first. */
static constexpr size_t RTS_MAX_WRECKS = 200;
/** A wreck smokes for this many ticks (about 50 seconds). */
static constexpr uint16_t RTS_WRECK_SMOKE_TICKS = 1850;
/** Ticks between puffs of smoke of a wreck. */
static constexpr uint RTS_WRECK_SMOKE_INTERVAL = 14;

std::vector<RtsWreck> _rts_wrecks;

/** A vehicle that is driving in this tick. */
struct RtsMovingVehicle {
	SquadID squad; ///< The vehicle.
	SoldierID part; ///< Its only member, or the car of a train that drives ahead.
	Owner owner; ///< Its owner.
	int32_t x; ///< X in RTS units.
	int32_t y; ///< Y in RTS units.
	int32_t hx; ///< X of the direction it drives in, with a length of 256.
	int32_t hy; ///< Y of the direction it drives in, with a length of 256.
	int32_t radius; ///< Its size.
	bool crushes; ///< Does it run over people?
};

/** The vehicles driving in this tick. Made at the start of the tick, not part of the game state. */
static std::vector<RtsMovingVehicle> _rts_moving_vehicles;

/**
 * Get the properties of a kind of vehicle.
 * @param type The kind of vehicle.
 * @return The properties.
 */
const RtsVehicleInfo &RtsGetVehicleInfo(RtsUnitType type)
{
	if (type >= RtsUnitType::End) type = RtsUnitType::Infantry;
	return _rts_vehicles[to_underlying(type)];
}

/**
 * Find a kind of vehicle by its name in console commands.
 * @param name The name.
 * @return The kind of vehicle, or std::nullopt.
 */
std::optional<RtsUnitType> RtsParseVehicle(std::string_view name)
{
	for (uint i = 1; i < to_underlying(RtsUnitType::Train); i++) { // Trains need tracks, see CmdRtsBuyTrain().
		if (name == _rts_vehicles[i].name) return static_cast<RtsUnitType>(i);
	}
	return std::nullopt;
}

/**
 * Hit points of an unhurt soldier or an undamaged vehicle.
 * @param type The kind of unit.
 * @return The hit points.
 */
uint16_t RtsUnitMaxHp(RtsUnitType type)
{
	return RtsGetVehicleInfo(type).hp;
}

/* ---------------------------------------------------------------------------------------------- */
/* Driving                                                                                          */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Where a driving unit goes: the first waypoint that is not right below it.
 * @param sq The unit.
 * @param[out] dx X of the vector to the waypoint.
 * @param[out] dy Y of the vector to the waypoint.
 * @return \c false if there is no such waypoint.
 */
static bool RtsGetHeading(const Squad *sq, int64_t &dx, int64_t &dy)
{
	for (size_t i = sq->path_pos; i < sq->path.size(); i++) {
		dx = static_cast<int64_t>(TileX(sq->path[i])) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2 - sq->x;
		dy = static_cast<int64_t>(TileY(sq->path[i])) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2 - sq->y;
		if (std::abs(dx) + std::abs(dy) >= RTS_WAYPOINT_MIN_DISTANCE) return true;
	}
	return false;
}

/** Make the list of vehicles that drive in this tick. Called at the start of the tick. */
void RtsCollectMovingVehicles()
{
	_rts_moving_vehicles.clear();
	for (const Squad *sq : Squad::Iterate()) {
		if (sq->type == RtsUnitType::Train) {
			for (SoldierID id : sq->soldiers) {
				const Soldier *s = Soldier::Get(id);
				const Train *v = Train::GetIfValid(s->car);
				if (v == nullptr || v->First()->cur_speed == 0 || !v->IsMovingFront() || s->aboard) continue;
				const Point dir = RtsDirectionVector(v->GetMovingDirection());
				_rts_moving_vehicles.push_back({ sq->index, id, sq->owner, s->x, s->y, dir.x, dir.y, RtsGetVehicleInfo(s->type).radius, true });
			}
			continue;
		}
		if (!sq->IsVehicle() || sq->state != SquadState::Moving) continue;
		int64_t dx, dy;
		if (!RtsGetHeading(sq, dx, dy)) continue;
		const int64_t len = std::max<int64_t>(1, RtsIntSqrt(static_cast<uint64_t>(dx * dx + dy * dy)));
		const RtsVehicleInfo &vi = RtsGetVehicleInfo(sq->type);
		_rts_moving_vehicles.push_back({ sq->index, sq->soldiers.front(), sq->owner, sq->x, sq->y, static_cast<int32_t>(dx * 256 / len), static_cast<int32_t>(dy * 256 / len), vi.radius, vi.crushes });
	}
}

/**
 * Must a vehicle wait because another one drives right in front of it?
 * Only vehicles going roughly the same way count, so vehicles that meet do not block each other.
 * @param sq The vehicle.
 * @return \c true if it should wait.
 */
static bool RtsMustWaitForVehicle(const Squad *sq)
{
	/* Now and then push through, so nothing can block a vehicle for ever. */
	if ((TimerGameTick::counter / 64 + sq->index.base()) % 4 == 0) return false;

	const RtsMovingVehicle *me = nullptr;
	for (const RtsMovingVehicle &m : _rts_moving_vehicles) {
		if (m.squad == sq->index) me = &m;
	}
	if (me == nullptr) return false;

	for (const RtsMovingVehicle &m : _rts_moving_vehicles) {
		if (&m == me || !Soldier::IsValidID(m.part) || RtsIsTrainCar(Soldier::Get(m.part)->type)) continue; // For trains see RtsMustWaitForTrain().
		const int64_t dx = m.x - me->x;
		const int64_t dy = m.y - me->y;
		const int64_t gap = me->radius + m.radius + RTS_FOLLOW_GAP;
		if (dx * dx + dy * dy > gap * gap) continue;
		if (me->hx * m.hx + me->hy * m.hy < 256 * 128) continue; // Going another way.
		if (dx * me->hx + dy * me->hy <= 0) continue; // Not ahead.
		/* Side by side, each may see the other ahead: then the one with the lower number goes first. */
		if (dx * m.hx + dy * m.hy <= 0 && m.squad > me->squad) continue;
		return true;
	}
	return false;
}

/**
 * Turn a direction by one step of 45 degrees towards another one.
 * @param cur The direction now.
 * @param want The wanted direction.
 * @return The new direction.
 */
Direction RtsTurnStep(Direction cur, Direction want)
{
	const uint diff = (to_underlying(want) - to_underlying(cur)) & 7;
	if (diff == 0) return cur;
	return static_cast<Direction>((to_underlying(cur) + (diff <= 4 ? 1 : 7)) & 7);
}

/**
 * Where the crew of a towed gun is. Only for the picture: the gun and its crew are one unit.
 * @param v The gun.
 * @return Position of each soldier relative to the gun, in RTS units.
 */
std::array<Point, 4> RtsGetGunCrew(const Soldier *v)
{
	/* Forward and right of the gun: at the wheels and the trail to push it, else behind it and next to the ammunition. */
	static const std::array<Point, 4> pushing{{ {-36, 68}, {-36, -68}, {-100, 32}, {-100, -32} }};
	static const std::array<Point, 4> firing{{ {-32, 44}, {-56, -36}, {-104, 8}, {-72, -100} }};
	std::array<Point, 4> crew = v->deploy * 2 < RtsGetVehicleInfo(v->type).deploy_ticks ? pushing : firing;
	const Point f = RtsDirectionVector(v->direction);
	const Point r = RtsDirectionVector(ChangeDir(v->direction, DirDiff::Right90));
	for (Point &p : crew) p = { (p.x * f.x + p.y * r.x) / 256, (p.x * f.y + p.y * r.y) / 256 };
	return crew;
}

/** Run one game tick of a vehicle: turn, drive, and fight. */
void Squad::VehicleTick()
{
	if (this->soldiers.empty()) return;
	Soldier *v = Soldier::Get(this->soldiers.front());
	if (!v->IsAlive()) return;
	const RtsVehicleInfo &vi = RtsGetVehicleInfo(this->type);
	const Direction old_direction = v->direction;
	const Direction old_turret = v->turret;

	if (v->turn_wait > 0) v->turn_wait--;

	/* Guns deploy when they stand, and pack up before they drive. */
	const bool artillery = RtsGetWeaponInfo(this->weapon).IsArtillery();
	const uint16_t old_deploy = v->deploy;
	if (this->state == SquadState::Idle) {
		if (v->deploy < vi.deploy_ticks) v->deploy++;
	} else {
		v->deploy = v->deploy > vi.pack_speed ? v->deploy - vi.pack_speed : 0;
	}

	/* Where should the hull point? */
	Direction want = v->direction;
	int64_t dx, dy;
	const bool driving = this->state == SquadState::Moving && v->deploy == 0;
	bool aimed = false;
	if (driving) {
		if (RtsGetHeading(this, dx, dy)) want = RtsTurnTowards(v->direction, dx, dy);
	} else if (artillery) {
		int32_t ax, ay;
		if (this->state == SquadState::Idle && this->GetArtilleryAim(ax, ay)) {
			want = RtsTurnTowards(v->direction, ax - this->x, ay - this->y);
			aimed = want == v->direction;
		}
	} else {
		/* Standing: turn the thick front armour towards the enemy. */
		const Squad *e = Squad::GetIfValid(this->enemy);
		if (e != nullptr) want = RtsTurnTowards(v->direction, e->x - this->x, e->y - this->y);
	}
	if (want != v->direction && v->turn_wait == 0) {
		v->direction = RtsTurnStep(v->direction, want);
		v->turret = static_cast<Direction>((to_underlying(v->turret) + to_underlying(v->direction) - to_underlying(old_direction)) & 7); // The turret turns with the hull.
		v->turn_wait = vi.turn_ticks;
	}
	this->facing = v->direction;

	v->moving = false;
	if (driving && want == v->direction && !RtsMustWaitForVehicle(this) && !RtsMustWaitForTrain(this)) {
		int speed = RtsWalkSpeed(this->GetTile(), this->type);
		if (v->turn_wait > 0) speed = std::max(1, speed / 2); // Slower in curves.
		const int32_t old_x = this->x;
		const int32_t old_y = this->y;
		this->Advance(speed);
		v->x = this->x;
		v->y = this->y;
		v->moving = this->x != old_x || this->y != old_y;
		if (v->moving) v->anim++;

		const TileIndex tile = this->GetTile();
		if (vi.crushes && v->moving && IsTileType(tile, TileType::Trees)) {
			DoClearSquare(tile);
			RtsAddImpact(RtsEffectType::Dust, v->x, v->y, 0);
		}
	}

	if (artillery) {
		RtsArtilleryCombatTick(this, v, aimed);
	} else {
		RtsVehicleCombatTick(this, v);
	}

	v->UpdateDrawCache();
	if (v->direction != old_direction || v->turret != old_turret || v->deploy != old_deploy) v->MarkDirty();
}

/* ---------------------------------------------------------------------------------------------- */
/* People and driving vehicles                                                                      */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Is a point on the way of a driving vehicle?
 * @param m The vehicle.
 * @param x X of the point in RTS units.
 * @param y Y of the point in RTS units.
 * @param look_ahead How far ahead of the vehicle to look, in RTS units.
 * @param margin Free room wanted beside the vehicle, in RTS units.
 * @param[out] side On which side of the way the point is: -1 or 1.
 * @return \c true if the vehicle will drive over (or close to) the point.
 */
static bool RtsIsInWayOf(const RtsMovingVehicle &m, int32_t x, int32_t y, int look_ahead, int margin, int &side)
{
	const int64_t px = x - m.x;
	const int64_t py = y - m.y;
	const int64_t along = (px * m.hx + py * m.hy) / 256;
	if (along < -m.radius / 2 || along > m.radius + look_ahead) return false;
	const int64_t across = (py * m.hx - px * m.hy) / 256;
	if (std::abs(across) > m.radius + margin) return false;
	side = across >= 0 ? 1 : -1;
	return true;
}

/**
 * Should a soldier step aside for a driving vehicle?
 * He always makes room for his own side in time; an enemy vehicle he may notice too late.
 * @param s The soldier.
 * @param owner His owner.
 * @param[out] spot Where to go instead of his place, only changed when he steps aside.
 * @return \c true if he should.
 */
bool RtsGetDodgePoint(const Soldier *s, Owner owner, Point &spot)
{
	for (const RtsMovingVehicle &m : _rts_moving_vehicles) {
		const bool enemy = RtsAreEnemies(owner, m.owner);
		const int look_ahead = enemy ? static_cast<int>(s->index.base() * 37 % 8) * 24 - 24 : RTS_TILE_UNITS;
		int side;
		if (!RtsIsInWayOf(m, s->x, s->y, look_ahead, 16, side)) continue;

		/* To the nearer side, or the other one when there is a house. */
		for (int k : { side, -side }) {
			const Point p = { s->x - m.hy * k * RTS_DODGE_STEP / 256, s->y + m.hx * k * RTS_DODGE_STEP / 256 };
			if (!RtsIsTileWalkable(RtsTileAt(p.x, p.y))) continue;
			spot = p;
			return true;
		}
	}
	return false;
}

/**
 * Driving vehicles meet people: civilians run away, and tanks run over everybody who is not fast enough,
 * except soldiers of their own side. Called once per tick, after the squads moved.
 */
void RtsVehiclesMeetPeople()
{
	if (_rts_moving_vehicles.empty()) return;

	for (Civilian *c : Civilian::Iterate()) {
		if (!c->IsVisible() || c->state == CivilianState::Fleeing) continue;
		const uint attention = c->index.base() * 37 % 8;
		if (attention < 2) continue; // Lost in thought, or frozen with fear.
		for (const RtsMovingVehicle &m : _rts_moving_vehicles) {
			int side;
			if (!RtsIsInWayOf(m, c->x, c->y, static_cast<int>(attention) * 40, 16, side)) continue;
			c->Panic(m.x, m.y);
			break;
		}
	}

	for (const RtsMovingVehicle &m : _rts_moving_vehicles) {
		if (!m.crushes) continue;
		/* It may have been destroyed or have waited in this tick. */
		const Squad *sq = Squad::GetIfValid(m.squad);
		if (sq == nullptr || sq->soldiers.empty()) continue;
		const Soldier *v = Soldier::GetIfValid(m.part);
		if (v == nullptr || !v->IsAlive() || !v->moving) continue;

		constexpr int64_t radius2 = static_cast<int64_t>(RTS_CRUSH_RADIUS) * RTS_CRUSH_RADIUS;
		for (Soldier *s : Soldier::Iterate()) {
			if (s->IsVehicle() || !s->IsOnMap() || RtsDistanceSquared(v->x, v->y, s->x, s->y) > radius2) continue;
			const Squad *o = Squad::GetIfValid(s->squad);
			if (o == nullptr || !RtsAreEnemies(sq->owner, o->owner)) continue;
			s->hp = 0;
			s->MarkDirty();
			Debug(Facility::Misc, Severity::Debug1, "[rts] tick {}: a soldier of squad {} is run over by {}", TimerGameTick::counter, o->index, sq->index);
		}
		for (Civilian *c : Civilian::Iterate()) {
			if (!c->IsVisible() || RtsDistanceSquared(v->x, v->y, c->x, c->y) > radius2) continue;
			RtsHitCivilian(c, RTS_CIVILIAN_HP, sq->owner, false, v->x, v->y);
		}
	}
}

/**
 * A bullet, shell or rocket hits a vehicle. The armour on that side takes a part of the damage, or all of it.
 * @param v The vehicle.
 * @param damage Damage of the hit.
 * @param penetration How thick armour the weapon can pierce.
 * @param from_x X where the shot came from, in RTS units.
 * @param from_y Y where the shot came from, in RTS units.
 * @return \c true if the armour was pierced.
 */
bool RtsHitVehicleUnit(Soldier *v, uint damage, uint penetration, int32_t from_x, int32_t from_y)
{
	const RtsVehicleInfo &vi = RtsGetVehicleInfo(v->type);
	const Point f = RtsDirectionVector(v->direction);
	const int64_t dx = from_x - v->x;
	const int64_t dy = from_y - v->y;
	const int64_t len = std::max<int64_t>(1, RtsIntSqrt(static_cast<uint64_t>(dx * dx + dy * dy)));
	const int64_t dot = (dx * f.x + dy * f.y) / len; // 256 * cosine of the angle.

	/* From within 60 degrees of straight ahead: the front; the same behind: the rear. */
	uint armour = vi.armour_side;
	if (dot >= 128) armour = vi.armour_front;
	if (dot <= -128) armour = vi.armour_rear;
	if (penetration <= armour) return false;

	const uint loss = std::max<uint>(1, (damage * (penetration - armour) + penetration / 2) / penetration);
	RtsLoseHp(v, loss);
	return true;
}

/* ---------------------------------------------------------------------------------------------- */
/* Passengers                                                                                       */
/* ---------------------------------------------------------------------------------------------- */

/**
 * The first squad inside a carrier.
 * @param carrier The carrier.
 * @return The squad, or \c nullptr if it is empty.
 */
Squad *RtsGetPassengers(const Squad *carrier)
{
	for (Squad *sq : Squad::Iterate()) {
		if (sq->carrier == carrier->index) return sq;
	}
	return nullptr;
}

/**
 * Number of squads a carrier can take: one, or one for every car of a train that carries troops.
 * @param carrier The carrier.
 * @return The number, 0 if it is no carrier.
 */
uint RtsGetCarrierPlaces(const Squad *carrier)
{
	uint places = 0;
	for (SoldierID id : carrier->soldiers) {
		if (RtsGetVehicleInfo(Soldier::Get(id)->type).capacity > 0) places++;
	}
	return places;
}

/**
 * Size of the largest squad that can get into a carrier.
 * @param carrier The carrier.
 * @return Number of soldiers, 0 if it is no carrier.
 */
uint RtsGetCarrierCapacity(const Squad *carrier)
{
	uint capacity = 0;
	for (SoldierID id : carrier->soldiers) capacity = std::max<uint>(capacity, RtsGetVehicleInfo(Soldier::Get(id)->type).capacity);
	return capacity;
}

/**
 * Which part of a carrier does a squad get into? Every squad has its own car of a train.
 * @param carrier The carrier.
 * @param passengers The squad, inside it or on the way.
 * @return The part of the carrier.
 */
const Soldier *RtsGetCarrierPart(const Squad *carrier, const Squad *passengers)
{
	const Soldier *part = Soldier::Get(carrier->soldiers.front());
	if (carrier->type != RtsUnitType::Train) return part;
	uint place = 0;
	for (const Squad *sq : Squad::Iterate()) {
		if (sq->index >= passengers->index) break;
		if (sq->carrier == carrier->index || sq->board == carrier->index) place++;
	}
	for (SoldierID id : carrier->soldiers) {
		const Soldier *s = Soldier::Get(id);
		if (RtsGetVehicleInfo(s->type).capacity == 0) continue;
		part = s;
		if (place-- == 0) break;
	}
	return part;
}

/**
 * Is there a free place in a carrier, also when all squads on their way to it are inside?
 * @param carrier The carrier.
 * @param for_squad The squad that wants to get in.
 * @return \c true if the squad can get in.
 */
bool RtsIsCarrierFree(const Squad *carrier, const Squad *for_squad)
{
	uint taken = 0;
	for (const Squad *sq : Squad::Iterate()) {
		if (sq == for_squad) continue;
		if (sq->carrier == carrier->index || sq->board == carrier->index) taken++;
	}
	return taken < RtsGetCarrierPlaces(carrier);
}

/**
 * A squad gets out of its carrier: the soldiers come out at the rear, or at the side of a car of a train.
 * @param sq The squad.
 * @param part The part of the carrier it is in.
 */
static void RtsLetSquadOut(Squad *sq, const Soldier *part)
{
	sq->carrier = SquadID::Invalid();
	sq->facing = part->direction;

	const bool train = RtsIsTrainCar(part->type);
	auto beside = [part](Direction dir, int distance) {
		const Point f = RtsDirectionVector(dir);
		return Point{ part->x + f.x * distance / 256, part->y + f.y * distance / 256 };
	};
	Direction out = train ? ChangeDir(part->direction, DirDiff::Right90) : ReverseDir(part->direction);
	const int distance = train ? RTS_TILE_UNITS : RTS_TILE_UNITS * 3 / 4;
	Point centre = beside(out, distance);
	if (train && !RtsIsTileWalkable(RtsTileAt(centre.x, centre.y))) {
		out = ReverseDir(out);
		centre = beside(out, distance);
	}
	const Point door = beside(out, RtsGetVehicleInfo(part->type).radius);
	if (!RtsIsTileWalkable(RtsTileAt(centre.x, centre.y))) centre = { part->x, part->y };
	if (train) sq->facing = out;
	sq->x = centre.x;
	sq->y = centre.y;
	sq->Stop(); // Also restarts the path from here, and looks for cover.

	const RtsWeaponInfo &wi = RtsGetWeaponInfo(sq->weapon);
	for (SoldierID id : sq->soldiers) {
		Soldier *s = Soldier::Get(id);
		s->aboard = false;
		s->has_post = false;
		s->x = door.x;
		s->y = door.y;
		s->direction = sq->facing;
		s->cooldown = static_cast<uint16_t>(RandomRange(wi.reload / 2 + 1));
		s->UpdateDrawCache();
	}
}

/**
 * Let all squads out of a carrier.
 * @param carrier The carrier.
 */
void RtsLetPassengersOut(Squad *carrier)
{
	std::vector<std::pair<Squad *, const Soldier *>> inside;
	for (Squad *sq : Squad::Iterate()) {
		if (sq->carrier == carrier->index) inside.emplace_back(sq, RtsGetCarrierPart(carrier, sq));
	}
	for (const auto &[sq, part] : inside) RtsLetSquadOut(sq, part);
}

/** The squad gets into the carrier it was ordered to. */
void Squad::GetAboard()
{
	RtsDeselectSquad(this->index);
	const SquadID carrier = this->board;
	this->ClearOrders();
	this->Stop();
	this->carrier = carrier;
	this->enemy = SquadID::Invalid();
	this->need_posts = false;
	for (SoldierID id : this->soldiers) {
		Soldier *s = Soldier::Get(id);
		s->MarkDirty();
		s->coord = {INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN};
		s->aboard = true;
		s->has_post = false;
		s->moving = false;
		s->digging = false;
		s->fire_anim = 0;
		s->burst_left = 0;
		s->target = SoldierID::Invalid();
	}
	this->RideAlong();
	const Squad *c = Squad::GetIfValid(carrier);
	if (c != nullptr) c->MarkDirty(); // Shows the passengers.
}

/** The squad is inside a carrier: it is always where the carrier is. */
void Squad::RideAlong()
{
	const Squad *c = Squad::GetIfValid(this->carrier);
	if (c == nullptr) return;
	const Soldier *part = RtsGetCarrierPart(c, this);
	this->x = this->seg_x = part->x;
	this->y = this->seg_y = part->y;
	for (SoldierID id : this->soldiers) {
		Soldier *s = Soldier::Get(id);
		s->x = part->x;
		s->y = part->y;
	}
}

/** Carry out an order to get into a carrier: walk to it, and get in when everybody is there. */
void Squad::FollowBoardOrder()
{
	if (this->board == SquadID::Invalid()) return;

	const Squad *c = Squad::GetIfValid(this->board);
	if (c == nullptr || c->owner != this->owner) {
		this->board = SquadID::Invalid();
		this->board_wait = 0;
		return;
	}

	const Soldier *part = RtsGetCarrierPart(c, this);
	if (RtsDistanceSquared(this->x, this->y, part->x, part->y) <= static_cast<int64_t>(RTS_BOARD_DISTANCE) * RTS_BOARD_DISTANCE) {
		if (this->state != SquadState::Idle) this->Stop();
		this->board_wait++;
		bool all = true;
		for (SoldierID id : this->soldiers) {
			const Soldier *s = Soldier::Get(id);
			if (s->IsAlive() && RtsDistanceSquared(s->x, s->y, part->x, part->y) > static_cast<int64_t>(RTS_BOARD_DISTANCE) * RTS_BOARD_DISTANCE) all = false;
		}
		if (all || this->board_wait >= RTS_BOARD_PATIENCE) this->GetAboard();
		return;
	}

	this->board_wait = 0;
	if ((TimerGameTick::counter + this->index.base()) % RTS_BOARD_THINK_INTERVAL != 0) return;
	const TileIndex goal = part->GetTile();
	if (this->state == SquadState::NeedPath || (this->state == SquadState::Moving && goal == this->dest)) return;
	this->GoTo(goal);
}

/* ---------------------------------------------------------------------------------------------- */
/* Wrecks                                                                                           */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Redraw a wreck.
 * @param w The wreck.
 */
static void RtsMarkWreckDirty(const RtsWreck &w)
{
	const Point pt = RtsToScreen(w.x, w.y, RtsGroundHeight(w.x, w.y));
	constexpr int zb = static_cast<int>(ZOOM_BASE);
	MarkAllViewportsDirty(pt.x - 22 * zb, pt.y - 30 * zb, pt.x + 22 * zb, pt.y + 14 * zb);
}

/**
 * Leave the wreck of a destroyed vehicle.
 * @param v The vehicle.
 */
void RtsAddWreck(const Soldier *v)
{
	if (_rts_wrecks.size() >= RTS_MAX_WRECKS) {
		RtsMarkWreckDirty(_rts_wrecks.front());
		_rts_wrecks.erase(_rts_wrecks.begin());
	}
	_rts_wrecks.push_back({ v->x, v->y, v->type, v->direction, RTS_WRECK_LIFE });
	RtsMarkWreckDirty(_rts_wrecks.back());
}

/** Wrecks smoke, and disappear after a while. */
void RtsWreckTick()
{
	for (size_t i = 0; i < _rts_wrecks.size(); i++) {
		RtsWreck &w = _rts_wrecks[i];
		const bool burning = w.IsBurning();
		if (w.life > 0) w.life--;
		if (burning && w.life % RTS_WRECK_FIRE_FRAME_TICKS == 0) RtsMarkWreckDirty(w);
		if (burning && !w.IsBurning()) RtsMarkWreckDirty(w);
		if (w.life > RTS_WRECK_LIFE - RTS_WRECK_SMOKE_TICKS && w.life % RTS_WRECK_SMOKE_INTERVAL == 0) {
			RtsAddImpact(RtsEffectType::Smoke, w.x, w.y, 0);
		}
	}
	std::erase_if(_rts_wrecks, [](const RtsWreck &w) {
		if (w.life > 0) return false;
		RtsMarkWreckDirty(w);
		return true;
	});
}

/**
 * Does a wreck stand between a soldier close to it and a shooter?
 * @param x X of the soldier in RTS units.
 * @param y Y of the soldier in RTS units.
 * @param sx X of the shooter in RTS units.
 * @param sy Y of the shooter in RTS units.
 * @return \c true if he is in the cover of a wreck.
 */
bool RtsIsBehindWreck(int32_t x, int32_t y, int32_t sx, int32_t sy)
{
	for (const RtsWreck &w : _rts_wrecks) {
		const int64_t dx = w.x - x;
		const int64_t dy = w.y - y;
		const int64_t reach = RtsGetVehicleInfo(w.type).radius + RTS_WRECK_HUG;
		const int64_t d2 = dx * dx + dy * dy;
		if (d2 > reach * reach) continue;
		/* The shooter must be on the other side: within 45 degrees of the direction of the wreck, and not closer than it. */
		const int64_t vx = sx - x;
		const int64_t vy = sy - y;
		const int64_t v2 = vx * vx + vy * vy;
		const int64_t dot = dx * vx + dy * vy;
		if (v2 <= d2 || dot <= 0) continue;
		if (2 * dot >= static_cast<int64_t>(RtsIntSqrt(static_cast<uint64_t>(2 * d2))) * static_cast<int64_t>(RtsIntSqrt(static_cast<uint64_t>(v2)))) return true;
	}
	return false;
}

/**
 * Mix the wrecks into the network checksum.
 * @param hash The checksum so far (FNV-1a).
 * @return The new checksum.
 */
uint32_t RtsWreckChecksum(uint32_t hash)
{
	for (const RtsWreck &w : _rts_wrecks) {
		for (uint32_t v : { static_cast<uint32_t>(w.x), static_cast<uint32_t>(w.y), static_cast<uint32_t>(w.type), static_cast<uint32_t>(w.direction), static_cast<uint32_t>(w.life) }) {
			for (int i = 0; i < 4; i++) {
				hash ^= (v >> (i * 8)) & 0xFF;
				hash *= 16777619U;
			}
		}
	}
	return hash;
}
