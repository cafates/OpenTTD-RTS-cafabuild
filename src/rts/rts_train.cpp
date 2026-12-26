/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_train.cpp Armoured trains: driving where the player points, fighting, repairs and buying.
 *
 * The cars are real trains (see rts_train.h) and move with the code of OpenTTD. What is different:
 *  - There are no orders. The player points at a track, the path finder here looks for the way, also with changes of the
 *    direction, and the train drives it leg by leg. A leg ends where the train arrives or has to reverse.
 *  - It does not care about signals and reserved paths. Instead it looks ahead along its way and stops behind other trains,
 *    and all other trains stop in front of an armoured one.
 *  - It never breaks down and has no running costs, only the upkeep of the army.
 * All its cars share the same hit points. When they are gone the whole train blows up, and the wreck blocks the track for a while.
 *
 * The guns fire like the artillery (see rts_artillery.cpp) and only while the train stands, the machine guns always.
 *
 * Everything here runs in the game loop on every client: integer maths only.
 */

#include "../stdafx.h"
#include "../command_func.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../debug.h"
#include "../depot_map.h"
#include "../direction_func.h"
#include "../engine_base.h"
#include "../engine_func.h"
#include "../group.h"
#include "../landscape.h"
#include "../map_func.h"
#include "../pathfinder/follow_track.hpp"
#include "../pbs.h"
#include "../rail.h"
#include "../rail_map.h"
#include "../spritecache.h"
#include "../station_map.h"
#include "../track_func.h"
#include "../train.h"
#include "../tunnelbridge_map.h"
#include "../vehicle_func.h"
#include "../window_func.h"
#include "../core/random_func.hpp"
#include "../timer/timer_game_calendar.h"
#include "../timer/timer_game_economy.h"
#include "../timer/timer_game_tick.h"
#include "rts_artillery.h"
#include "rts_building.h"
#include "rts_combat.h"
#include "rts_effects.h"
#include "rts_gui.h"
#include "rts_sound.h"
#include "rts_sprites.h"
#include "rts_train.h"
#include "rts_unit.h"
#include "rts_vehicle.h"

#include <queue>
#include <ranges>
#include <unordered_set>

#include "table/strings.h"

#include "../safeguards.h"

/** Prices and weights, in the order of #RtsUnitType, starting with the locomotive. */
static const RtsCarInfo _rts_cars[] = {
	{ STR_RTS_TRAIN_ENGINE, STR_RTS_TRAIN_ENGINE_TOOLTIP, 25000, 90 },
	{ STR_RTS_TRAIN_GUN,    STR_RTS_TRAIN_GUN_TOOLTIP,    28000, 50 },
	{ STR_RTS_TRAIN_MG,     STR_RTS_TRAIN_MG_TOOLTIP,     14000, 40 },
	{ STR_RTS_TRAIN_TROOPS, STR_RTS_TRAIN_TROOPS_TOOLTIP, 12000, 35 },
};
static_assert(std::size(_rts_cars) == RTS_CAR_TYPES);

/** Length of a car along the track, in world pixels. */
static constexpr int RTS_CAR_LENGTH = VEHICLE_LENGTH;
/** Power of the locomotive in hp. */
static constexpr uint16_t RTS_TRAIN_POWER = 3000;
/** Cost of reversing for the path finder, in world pixels. */
static constexpr int RTS_REVERSE_COST = 160;
/** Cost of a train that stands in the way, in world pixels. */
static constexpr int RTS_OCCUPIED_COST = 40 * TILE_SIZE;
/** Cost of driving against a one-way signal, in world pixels. */
static constexpr int RTS_ONEWAY_COST = 8 * TILE_SIZE;
/** The path finder gives up after this many pieces of track. */
static constexpr size_t RTS_MAX_RAIL_NODES = 20000;
/** The train gives up after reversing this many times for one order. */
static constexpr uint8_t RTS_MAX_TRAIN_LEGS = 12;
/** A train that cannot drive on looks for another way this often, in ticks. */
static constexpr uint16_t RTS_STALLED_TICKS = 222;
/** Trains look this many tiles ahead for others on the track. */
static constexpr int RTS_LOOK_AHEAD_TILES = 8;
/** A train stops when the free track between it and another one is not longer than this, in world pixels. */
static constexpr int RTS_TRAIN_GAP = 6;
/** Trains check their orders and look for targets this often, in ticks. */
static constexpr uint RTS_TRAIN_THINK_INTERVAL = 16;
/** A train with an order to attack that cannot get close enough tries again this often, in ticks. */
static constexpr uint RTS_TRAIN_APPROACH_INTERVAL = 256;
/** A standing train is repaired this close to a depot or workshop, in tiles. */
static constexpr int RTS_TRAIN_SERVICE_TILES = 5;
/** Ticks between two steps of the repair. */
static constexpr uint RTS_TRAIN_REPAIR_INTERVAL = 4;
/** Hit points gained in one step of the repair. */
static constexpr uint RTS_TRAIN_REPAIR_STEP = 2;
/** Value of Train::crash_anim_pos of a train that is taken away without a fight: the wreck disappears after about 3 seconds. */
static constexpr uint16_t RTS_REMOVED_CRASH_POS = 4300;

/** Where the cars of the armoured trains are, for a quick look whether there is one near. Made in every tick, not part of the game state. */
static std::vector<TileIndex> _rts_armoured_tiles;

/* ---------------------------------------------------------------------------------------------- */
/* The train and its squad                                                                          */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Get what a player needs to know about a kind of car.
 * @param type The kind of car.
 * @return The information.
 */
const RtsCarInfo &RtsGetCarInfo(RtsUnitType type)
{
	assert(RtsIsTrainCar(type));
	return _rts_cars[to_underlying(type) - to_underlying(RtsUnitType::Train)];
}

/**
 * Get the train of a squad.
 * @param sq The squad, an armoured train.
 * @return The front of the train, or \c nullptr if it does not exist any more.
 */
static Train *RtsGetTrain(const Squad *sq)
{
	if (sq->type != RtsUnitType::Train || sq->soldiers.empty()) return nullptr;
	Train *t = Train::GetIfValid(Soldier::Get(sq->soldiers.front())->car);
	return t == nullptr || !RtsIsArmouredCar(t) ? nullptr : t->First();
}

/**
 * Get the squad of an armoured train.
 * @param v A part of the train.
 * @return The squad, or \c nullptr if it has none any more.
 */
static Squad *RtsGetTrainSquad(const Vehicle *v)
{
	Squad *sq = Squad::GetIfValid(v->rts_squad);
	return sq == nullptr || sq->type != RtsUnitType::Train ? nullptr : sq;
}

/**
 * Hit points of an unhurt unit: those of the whole train for its cars.
 * @param s The soldier, vehicle or car.
 * @return The hit points.
 */
uint16_t RtsGetMaxHp(const Soldier *s)
{
	if (!RtsIsTrainCar(s->type)) return RtsUnitMaxHp(s->type);
	const Squad *sq = Squad::GetIfValid(s->squad);
	if (sq == nullptr) return RtsUnitMaxHp(s->type);
	uint hp = 0;
	for (SoldierID id : sq->soldiers) hp += RtsUnitMaxHp(Soldier::Get(id)->type);
	return ClampTo<uint16_t>(hp);
}

/**
 * Get what a train cost, for the upkeep.
 * @param sq The train.
 * @return The price in pounds.
 */
uint32_t RtsGetTrainPrice(const Squad *sq)
{
	uint32_t price = 0;
	for (SoldierID id : sq->soldiers) price += RtsGetCarInfo(Soldier::Get(id)->type).price;
	return price;
}

/**
 * Change the hit points of all cars of a train.
 * @param sq The train.
 * @param hp The new hit points.
 */
static void RtsSetTrainHp(Squad *sq, uint hp)
{
	for (SoldierID id : sq->soldiers) {
		Soldier *s = Soldier::Get(id);
		s->hp = ClampTo<uint16_t>(hp);
	}
	/* The health bar is above the locomotive. */
	Soldier::Get(sq->soldiers.front())->MarkDirty();
}

/**
 * A vehicle is damaged. The cars of a train lose the hit points together.
 * @param v The vehicle.
 * @param loss The hit points it loses.
 */
void RtsLoseHp(Soldier *v, uint loss)
{
	const uint hp = v->hp > loss ? v->hp - loss : 0;
	Squad *sq = RtsIsTrainCar(v->type) ? Squad::GetIfValid(v->squad) : nullptr;
	if (sq != nullptr) {
		RtsSetTrainHp(sq, hp);
	} else {
		v->hp = static_cast<uint16_t>(hp);
	}
	v->MarkDirty();
}

/**
 * The squad is where its cars are.
 * @param sq The squad.
 * @param t The front of the train.
 */
static void RtsSyncCars(Squad *sq, const Train *t)
{
	for (SoldierID id : sq->soldiers) {
		Soldier *s = Soldier::Get(id);
		const Train *v = Train::GetIfValid(s->car);
		if (v == nullptr) continue;
		s->x = v->x_pos * RTS_SUBPIXELS;
		s->y = v->y_pos * RTS_SUBPIXELS;
		if (s->direction != v->direction) {
			/* The turret turns with the car. */
			s->turret = static_cast<Direction>((to_underlying(s->turret) + to_underlying(v->direction) - to_underlying(s->direction)) & 7);
			s->direction = v->direction;
		}
		s->moving = t->cur_speed > 0;
		s->aboard = v->vehstatus.Test(VehState::Hidden); // Nobody can hit it in a tunnel or depot.
	}
	const Soldier *engine = Soldier::Get(sq->soldiers.front());
	sq->x = sq->seg_x = engine->x;
	sq->y = sq->seg_y = engine->y;
	sq->facing = engine->direction;
}

/**
 * Create an armoured train in a depot. There must be room in the pools.
 * @param owner The owner.
 * @param depot The depot.
 * @param cars The cars in the order of the train, one of them the locomotive.
 * @param engine The engine that stands for the front car.
 * @param wagon The engine that stands for all others.
 * @return The squad.
 */
static Squad *RtsCreateTrain(CompanyID owner, TileIndex depot, std::span<const RtsUnitType> cars, const Engine *engine, const Engine *wagon)
{
	const DiagDirection dir = GetRailDepotDirection(depot);
	/* See _vehicle_initial_x_fract in train_cmd.cpp. */
	static constexpr DiagDirectionIndexArray<uint8_t> x_fract{10, 8, 4, 8};
	static constexpr DiagDirectionIndexArray<uint8_t> y_fract{8, 4, 8, 10};
	const int x = TileX(depot) * TILE_SIZE + x_fract[dir];
	const int y = TileY(depot) * TILE_SIZE + y_fract[dir];

	Squad *sq = Squad::Create(owner, RtsGetVehicleInfo(RtsUnitType::Train).weapon, x * RTS_SUBPIXELS, y * RTS_SUBPIXELS);
	sq->type = RtsUnitType::Train;
	sq->full_size = static_cast<uint8_t>(cars.size());

	Money price = 0;
	for (RtsUnitType type : cars) price += RtsGetCarInfo(type).price;

	const UnitID unit_number = GetFreeUnitNumber(VehicleType::Train);
	Train *front = nullptr;
	Train *last = nullptr;
	for (size_t i = 0; i < cars.size(); i++) {
		const Engine *e = i == 0 ? engine : wagon;
		Train *v = Train::Create();
		v->spritenum = static_cast<uint8_t>(RTS_CAR_SPRITENUM + to_underlying(cars[i]) - to_underlying(RtsUnitType::Train));
		v->engine_type = e->index;
		v->gcache.first_engine = EngineID::Invalid();
		v->direction = DiagDirToDir(dir);
		v->tile = depot;
		v->x_pos = x;
		v->y_pos = y;
		v->z_pos = GetSlopePixelZ(x, y, true);
		v->owner = owner;
		v->track = Track::Depot;
		v->vehstatus = {VehState::Hidden, VehState::DefaultPalette};
		v->cargo_type = e->GetDefaultCargoType();
		v->cargo_cap = 0;
		v->refit_cap = 0;
		v->railtypes = e->VehInfo<RailVehicleInfo>().railtypes;
		v->reliability = UINT16_MAX;
		v->reliability_spd_dec = 0;
		v->max_age = TimerGameCalendar::Date{INT32_MAX / 2};
		v->date_of_last_service = TimerGameEconomy::date;
		v->date_of_last_service_newgrf = TimerGameCalendar::date;
		v->build_year = TimerGameCalendar::year;
		v->sprite_cache.sprite_seq.Set(SPR_IMG_QUERY);
		v->random_bits = Random();
		v->group_id = DEFAULT_GROUP;
		if (i == 0) {
			v->SetFrontEngine();
			v->SetEngine();
			v->vehstatus.Set(VehState::Stopped);
			v->unitnumber = unit_number;
			v->value = price;
			front = v;
		} else {
			v->SetWagon();
			last->SetNext(v);
		}
		last = v;
		v->UpdatePosition();

		Soldier *s = Soldier::Create(sq->index, 0, sq->x, sq->y);
		s->type = cars[i];
		s->car = v->index;
		s->direction = v->direction;
		s->turret = v->direction;
		v->rts_squad = sq->index;
		v->rts_turret = to_underlying(s->turret);
		if (cars[i] == RtsUnitType::Train) {
			sq->soldiers.insert(sq->soldiers.begin(), s->index);
		} else {
			sq->soldiers.push_back(s->index);
		}
	}
	for (size_t i = 0; i < sq->soldiers.size(); i++) Soldier::Get(sq->soldiers[i])->slot = static_cast<uint8_t>(i);

	front->ConsistChanged(CCF_ARRANGE);
	UpdateTrainGroupID(front);
	for (Train *v = front; v != nullptr; v = v->Next()) GroupStatistics::CountEngine(v, 1);
	GroupStatistics::CountVehicle(front, 1);
	Company::Get(owner)->freeunits[VehicleType::Train].UseID(unit_number);

	RtsSetTrainHp(sq, RtsGetMaxHp(Soldier::Get(sq->soldiers.front())));
	RtsSyncCars(sq, front);
	return sq;
}

/**
 * All hit points of a train are gone: the whole train becomes a wreck on the track.
 * @param sq The train.
 */
void RtsWreckTrain(Squad *sq)
{
	Train *t = RtsGetTrain(sq);
	if (t != nullptr && !t->vehstatus.Test(VehState::Crashed)) RtsDestroyVehicle(t);
	for (SoldierID id : sq->soldiers) {
		Soldier *s = Soldier::Get(id);
		if (Vehicle *v = Vehicle::GetIfValid(s->car); v != nullptr) v->rts_squad = SquadID::Invalid();
		s->car = VehicleID::Invalid();
	}
}

/**
 * A squad is removed without a fight: its train disappears too.
 * @param sq The train.
 */
void RtsRemoveTrain(Squad *sq)
{
	Train *t = RtsGetTrain(sq);
	for (SoldierID id : sq->soldiers) {
		const Soldier *s = Soldier::GetIfValid(id);
		if (s == nullptr) continue;
		if (Vehicle *v = Vehicle::GetIfValid(s->car); v != nullptr) v->rts_squad = SquadID::Invalid();
	}
	if (t == nullptr || t->vehstatus.Test(VehState::Crashed)) return;
	t->Crash();
	t->crash_anim_pos = RTS_REMOVED_CRASH_POS;
}

/** Connect the squads with their trains after loading a game. */
void RtsTrainsAfterLoad()
{
	for (Squad *sq : Squad::Iterate()) {
		if (sq->type != RtsUnitType::Train) continue;
		const Train *t = RtsGetTrain(sq);
		bool valid = t != nullptr && !t->vehstatus.Test(VehState::Crashed);
		for (SoldierID id : sq->soldiers) {
			Soldier *s = Soldier::Get(id);
			Vehicle *v = Vehicle::GetIfValid(s->car);
			if (v == nullptr || !RtsIsArmouredCar(v) || RtsGetCarType(v) != s->type || v->First() != t) {
				valid = false;
				continue;
			}
			v->rts_squad = sq->index;
			v->rts_turret = to_underlying(s->turret);
			s->aboard = v->vehstatus.Test(VehState::Hidden);
		}
		if (sq->path.size() != sq->path_dirs.size() || (sq->state == SquadState::Moving && sq->path_pos >= sq->path.size())) valid = false;
		if (!valid) {
			Debug(Facility::Misc, Severity::Error, "[rts] armoured train {} is damaged in the savegame and removed", sq->index);
			delete sq;
		}
	}
}

/* ---------------------------------------------------------------------------------------------- */
/* Hooks in the code of the trains                                                                  */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Weight of a car.
 * @param v The car.
 * @return The weight in tonnes.
 */
uint16_t RtsGetCarWeight(const Vehicle *v)
{
	return RtsGetCarInfo(RtsGetCarType(v)).weight;
}

/**
 * Power of a car. OpenTTD expects it in the front vehicle, wherever the locomotive is.
 * @param v The car.
 * @return The power in hp.
 */
uint16_t RtsGetCarPower(const Vehicle *v)
{
	return v->IsFrontEngine() ? RTS_TRAIN_POWER : 0;
}

/**
 * Get the picture of a car.
 * @param v The car.
 * @param direction Where it points.
 * @param[out] result The sprites.
 */
void RtsGetCarImage(const Vehicle *v, Direction direction, VehicleSpriteSeq *result)
{
	const RtsUnitType type = RtsGetCarType(v);
	const PaletteID pal = RtsGetOwnerPalette(v->owner);
	const bool wreck = v->vehstatus.Test(VehState::Crashed);
	result->Set((wreck ? SPR_RTS_WRECK : SPR_RTS_HULL) + RtsVehicleSprite(type, direction));
	result->seq[0].pal = pal;
	if (wreck || RtsGetVehicleInfo(type).weapon == RtsWeapon::End) return;

	/* The turret turns relative to the direction of the car, which is not that of the picture in windows. */
	const Direction turret = static_cast<Direction>((v->rts_turret + to_underlying(direction) - to_underlying(v->direction)) & 7);
	result->seq[1].sprite = SPR_RTS_TURRET + RtsVehicleSprite(type, turret);
	result->seq[1].pal = pal;
	result->count = 2;
}

/**
 * Choose the way of an armoured train on a tile that it enters.
 * @param consist The front of the train.
 * @param tile The tile.
 * @param enterdir The direction in which it enters it.
 * @param tracks The tracks it can take, at least one.
 * @return The track.
 */
Track RtsChooseTrainTrack(const Train *consist, TileIndex tile, DiagDirection enterdir, TrackBits tracks)
{
	const Squad *sq = RtsGetTrainSquad(consist);
	if (sq != nullptr && sq->state == SquadState::Moving) {
		const size_t end = std::min<size_t>(sq->path.size(), sq->path_pos + 4);
		for (size_t i = sq->path_pos; i < end; i++) {
			if (sq->path[i] != tile) continue;
			const Track track = TrackdirToTrack(static_cast<Trackdir>(sq->path_dirs[i]));
			if (tracks.Test(track)) return track;
		}
	}
	const Track straight = DiagDirToDiagTrack(enterdir);
	return tracks.Test(straight) ? straight : FindFirstTrack(tracks);
}

/**
 * Length of the way over a tile.
 * @param td The track direction.
 * @return The length in world pixels.
 */
static int RtsTrackLength(Trackdir td)
{
	return IsDiagonalTrackdir(td) ? TILE_SIZE : TILE_SIZE / 2;
}

/**
 * How far is a vehicle beyond the middle of the track on its tile?
 * @param v The vehicle.
 * @param td Where it drives.
 * @return The distance in world pixels, negative when it has not reached the middle yet.
 */
static int RtsProgressOnTile(const Train *v, Trackdir td)
{
	const int fx = v->x_pos - static_cast<int>(TileX(v->tile) * TILE_SIZE);
	const int fy = v->y_pos - static_cast<int>(TileY(v->tile) * TILE_SIZE);
	switch (td) {
		case Trackdir::X_NE: return 8 - fx;
		case Trackdir::X_SW: return fx - 8;
		case Trackdir::Y_SE: return fy - 8;
		case Trackdir::Y_NW: return 8 - fy;
		/* The others only cross a corner of the tile. */
		case Trackdir::Upper_E: return fy - 4;
		case Trackdir::Upper_W: return fx - 4;
		case Trackdir::Lower_E: return fy - 12;
		case Trackdir::Lower_W: return fx - 12;
		case Trackdir::Left_S: return fx - 12;
		case Trackdir::Left_N: return 12 - fx;
		case Trackdir::Right_S: return fx - 4;
		case Trackdir::Right_N: return 4 - fx;
		default: return 0;
	}
}

/**
 * How far is it to the end of the planned way?
 * @param sq The train.
 * @param front The part that drives ahead.
 * @return The distance in world pixels; a large number when it is still far.
 */
static int RtsRemainingWay(const Squad *sq, const Train *front)
{
	if (sq->path_pos >= sq->path.size() || sq->path[sq->path_pos] != front->tile) return INT_MAX;
	if (sq->path.size() - sq->path_pos > 24) return INT_MAX;
	int left = -RtsProgressOnTile(front, static_cast<Trackdir>(sq->path_dirs[sq->path_pos]));
	for (size_t i = sq->path_pos; i + 1 < sq->path.size(); i++) {
		left += (RtsTrackLength(static_cast<Trackdir>(sq->path_dirs[i])) + RtsTrackLength(static_cast<Trackdir>(sq->path_dirs[i + 1]))) / 2;
		left += (DistanceManhattan(sq->path[i], sq->path[i + 1]) - 1) * TILE_SIZE; // A tunnel or bridge.
	}
	return left;
}

/**
 * How much free track is there between a train and the next one ahead?
 * An armoured train looks for all other trains, and all others only for the armoured ones.
 * @param consist The front engine of the train.
 * @param[out] blocker If not \c nullptr, the nearest car of the other train.
 * @return The free track in world pixels, or INT_MAX if no train is near.
 */
static int RtsGetGapAhead(const Train *consist, const Train **blocker = nullptr)
{
	const bool armoured = RtsIsArmouredCar(consist);
	const Train *front = consist->GetMovingFront();
	if (!armoured) {
		const TileIndex here = front->tile;
		/* Most trains are nowhere near an armoured one. */
		if (std::ranges::none_of(_rts_armoured_tiles, [here](TileIndex tile) { return DistanceMax(here, tile) <= static_cast<uint>(2 * RTS_LOOK_AHEAD_TILES); })) return INT_MAX;
	}
	Trackdir td = front->GetVehicleTrackdir();
	if (td == Trackdir::Invalid) return INT_MAX;

	const Point dir = RtsDirectionVector(front->GetMovingDirection());
	auto look_at = [&](TileIndex tile, Trackdir way, bool here, int between) {
		int gap = INT_MAX;
		const Track track = TrackdirToTrack(way);
		for (const Vehicle *v : VehiclesOnTile(tile)) {
			if (v->type != VehicleType::Train || v->First() == consist) continue;
			const Train *t = Train::From(v);
			if (t->track == Track::Depot || (!armoured && !RtsIsArmouredCar(t))) continue;
			const bool wormhole = t->track == Track::Wormhole;
			if (!wormhole && !t->track.Test(track) && !TracksOverlap(t->track | track)) continue;
			const int dx = t->x_pos - front->x_pos;
			const int dy = t->y_pos - front->y_pos;
			if ((here || wormhole) && dx * dir.x + dy * dir.y <= 0) continue; // Behind it.
			const int distance = std::max({std::abs(dx), std::abs(dy), between}) - RTS_CAR_LENGTH;
			if (distance >= gap) continue;
			gap = distance;
			if (blocker != nullptr) *blocker = t;
		}
		return gap;
	};

	TileIndex tile = front->tile;
	if (front->track == Track::Depot) {
		/* Another train that is just leaving the depot is on the same spot. */
		for (const Vehicle *v : VehiclesOnTile(tile)) {
			if (v->type != VehicleType::Train || v->First() == consist || Train::From(v)->track == Track::Depot) continue;
			if (armoured || RtsIsArmouredCar(v)) return 0;
		}
	}
	int gap = front->track == Track::Depot ? INT_MAX : look_at(tile, td, true, 0);
	int between = 0;
	CFollowTrackRail ft(consist);
	for (int i = 0; i < RTS_LOOK_AHEAD_TILES && gap == INT_MAX; i++) {
		if (!ft.Follow(tile, td)) break;
		TrackBits tracks = TrackdirBitsToTrackBits(ft.new_td_bits);
		if (tracks.Count() > 1) {
			if (armoured) {
				tracks = RtsChooseTrainTrack(consist, ft.new_tile, ft.exitdir, tracks);
			} else {
				tracks &= GetReservedTrackbits(ft.new_tile);
				if (tracks.Count() != 1) break; // It has not decided yet where to go.
			}
		}
		const Trackdir next = TrackEnterdirToTrackdir(FindFirstTrack(tracks), ft.exitdir);
		if (ft.is_station) {
			/* The follower jumps over the platform. */
			const TileIndexDiff diff = TileOffsByDiagDir(ft.exitdir);
			for (TileIndex t = ft.new_tile - diff * ft.tiles_skipped; t != ft.new_tile && gap == INT_MAX; t += diff) {
				gap = look_at(t, next, false, between);
				between += TILE_SIZE;
			}
			if (gap != INT_MAX) break;
		} else {
			between += ft.tiles_skipped * TILE_SIZE;
		}
		gap = look_at(ft.new_tile, next, false, between);
		between += RtsTrackLength(next);
		tile = ft.new_tile;
		td = next;
	}
	return gap;
}

/**
 * Must a train wait because an armoured train, or for an armoured one any train, is right in front of it?
 * @param consist The front engine of the train.
 * @return \c true if it must.
 */
bool RtsIsTrackOccupied(const Train *consist)
{
	return RtsGetGapAhead(consist) <= RTS_TRAIN_GAP;
}

/**
 * Trains slow down before an armoured train on their track, and armoured ones also at the end of their way.
 * @param consist The front engine of the train.
 * @param max_speed The speed it could drive.
 * @return The speed it may drive.
 */
int RtsLimitTrainSpeed(const Train *consist, int max_speed)
{
	if (_rts_armoured_tiles.empty()) return max_speed;
	if (RtsIsArmouredCar(consist)) {
		const Squad *sq = RtsGetTrainSquad(consist);
		if (sq != nullptr && sq->state == SquadState::Moving) {
			const int left = RtsRemainingWay(sq, consist->GetMovingFront());
			if (left < RTS_TRAIN_SPEED) max_speed = std::min(max_speed, 30 + std::max(left, 0));
		}
	}
	const int gap = RtsGetGapAhead(consist);
	if (gap != INT_MAX) max_speed = std::min(max_speed, 8 + std::max(gap - RTS_TRAIN_GAP, 0));
	return max_speed;
}

/** Remember where the armoured trains are. Called before the vehicles of the companies move. */
void RtsCollectArmouredTrains()
{
	_rts_armoured_tiles.clear();
	for (const Train *t : Train::Iterate()) {
		if (!RtsIsArmouredCar(t)) continue;
		if (std::ranges::find(_rts_armoured_tiles, t->tile) == _rts_armoured_tiles.end()) _rts_armoured_tiles.push_back(t->tile);
		/* In a tunnel or on a bridge it has the tile where it entered it. */
		if (t->track == Track::Wormhole) _rts_armoured_tiles.push_back(GetOtherTunnelBridgeEnd(t->tile));
	}
}

/* ---------------------------------------------------------------------------------------------- */
/* Path finder                                                                                      */
/* ---------------------------------------------------------------------------------------------- */

/** A piece of track where the part of the train that drives ahead can be. */
struct RtsRailNode {
	TileIndex tile; ///< The tile.
	Trackdir td; ///< Where the train drives on it.
	int cost; ///< Cost of the way.
	int leg; ///< Length of the way since the train started or reversed, in world pixels.
	int parent; ///< The node before it, or -1.
	bool reversed; ///< Does the train reverse to get here from the node before, or from where it stands?
};

/** What the path finder found. */
struct RtsRailPlan {
	std::vector<TileIndex> path; ///< Tiles until the train arrives or reverses, starting with the one where its front is.
	std::vector<uint8_t> dirs; ///< Track directions on these tiles.
	TileIndex goal = INVALID_TILE; ///< Where the train arrives in the end, or INVALID_TILE when there is no better place than here.
	bool reverse = false; ///< Must it reverse before it starts?
	bool last_leg = true; ///< Does it arrive at the end of the path?
};

/** Where a train starts. */
struct RtsRailStart {
	Owner owner; ///< Owner of the train.
	RailTypes railtypes; ///< Tracks it can use.
	TileIndex tile; ///< Tile of its front.
	Trackdir td; ///< Direction of its front.
	TileIndex back_tile = INVALID_TILE; ///< Tile of its back, or INVALID_TILE when it cannot reverse here.
	Trackdir back_td = Trackdir::Invalid; ///< Where the back would drive after reversing.
	int length; ///< Length of the train in world pixels.
	int min_leg; ///< It cannot stop before it has driven this far, in world pixels.
	VehicleID consist = VehicleID::Invalid(); ///< The train itself, which is not in its own way.
};

/**
 * Does a train stand on a track?
 * @param tile The tile.
 * @param track The track.
 * @param self This train does not count.
 * @return \c true if so.
 */
static bool RtsIsTrainStanding(TileIndex tile, Track track, VehicleID self)
{
	return HasVehicleOnTile(tile, [track, self](const Vehicle *v) {
		if (v->type != VehicleType::Train || v->First()->index == self || v->First()->cur_speed > 0) return false;
		const Train *t = Train::From(v);
		if (t->track == Track::Depot) return false;
		return t->track == Track::Wormhole || t->track.Test(track) || TracksOverlap(t->track | track);
	});
}

/**
 * Look for the best way of an armoured train.
 * @param start Where it is.
 * @param dest Where it should go, or INVALID_TILE to get out of the depot. If no track leads there, it goes as close as possible.
 * @param here Distance of the train to the destination now, in tiles.
 * @return The way.
 */
static RtsRailPlan RtsFindRailPath(const RtsRailStart &start, TileIndex dest, uint here)
{
	std::vector<RtsRailNode> nodes;
	using Entry = std::pair<int, int>; // Cost and number of the node, so the order is the same on every client.
	std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> open;
	std::unordered_set<uint32_t> closed; // Only for lookups.

	auto add = [&](RtsRailNode node) {
		open.emplace(node.cost, static_cast<int>(nodes.size()));
		nodes.push_back(node);
	};
	add({ start.tile, start.td, 0, 0, -1, false });
	if (start.back_tile != INVALID_TILE) add({ start.back_tile, start.back_td, RTS_REVERSE_COST, 0, -1, true });

	int best = -1;
	uint best_distance = here;
	CFollowTrackRail ft(start.owner, start.railtypes);
	while (!open.empty() && nodes.size() < RTS_MAX_RAIL_NODES) {
		const int index = open.top().second;
		open.pop();
		const RtsRailNode n = nodes[index];
		if (!closed.insert(n.tile.base() * 16 + to_underlying(n.td)).second) continue;

		const bool can_stop = !IsTileType(n.tile, TileType::TunnelBridge) && !IsRailDepotTile(n.tile);
		/* Is this the first leg of a train that is still in the depot? */
		bool first_leg = start.min_leg > 0;
		for (int i = index; first_leg && i >= 0 && nodes[i].leg > 0; i = nodes[i].parent) first_leg = !nodes[i].reversed;
		if (can_stop && n.leg > 0 && (!first_leg || n.leg >= start.min_leg)) {
			const uint distance = dest == INVALID_TILE ? 0 : DistanceManhattan(n.tile, dest);
			if (distance < best_distance) {
				best = index;
				best_distance = distance;
				if (distance == 0) break;
			}
		}

		/* Drive on. */
		if (ft.Follow(n.tile, n.td)) {
			/* The follower jumps to the end of platforms, but a train can stop on every tile of them. */
			TileIndex tile = ft.new_tile;
			int length = ft.tiles_skipped * TILE_SIZE;
			if (ft.is_station) {
				tile -= TileOffsByDiagDir(ft.exitdir) * ft.tiles_skipped;
				length = 0;
			}
			if (!IsRailDepotTile(tile)) {
				for (Trackdir td : ft.new_td_bits) {
					if (closed.contains(tile.base() * 16 + to_underlying(td))) continue;
					const int step = length + RtsTrackLength(td);
					int cost = n.cost + step;
					if (td != n.td) cost += 2; // Prefer straight tracks.
					if (HasOnewaySignalBlockingTrackdir(tile, td)) cost += RTS_ONEWAY_COST;
					if (RtsIsTrainStanding(tile, TrackdirToTrack(td), start.consist)) cost += RTS_OCCUPIED_COST;
					add({ tile, td, cost, n.leg + step, index, false });
				}
			}
		}

		/* Or reverse, when the whole train is beyond a point it may want to drive back to: then it starts from where its back is. */
		if (can_stop && dest != INVALID_TILE && n.leg >= start.length + RTS_CAR_LENGTH) {
			int back = index;
			while (n.leg - nodes[back].leg < start.length + RTS_CAR_LENGTH) back = nodes[back].parent;
			const RtsRailNode b = nodes[back];
			const Trackdir td = ReverseTrackdir(b.td);
			if (!IsRailDepotTile(b.tile) && !closed.contains(b.tile.base() * 16 + to_underlying(td))) {
				add({ b.tile, td, n.cost + RTS_REVERSE_COST, 0, index, true });
			}
		}
	}

	RtsRailPlan plan;
	if (best < 0) return plan;
	plan.goal = nodes[best].tile;

	/* The nodes of the first leg, from its end to its start. */
	std::vector<int> leg;
	for (int i = best; i >= 0; i = nodes[i].parent) {
		leg.push_back(i);
		if (nodes[i].reversed && nodes[i].parent >= 0) {
			leg.clear();
			plan.last_leg = false;
		}
	}
	plan.reverse = nodes[leg.back()].reversed;
	for (int i : leg | std::views::reverse) {
		plan.path.push_back(nodes[i].tile);
		plan.dirs.push_back(to_underlying(nodes[i].td));
	}
	return plan;
}

/**
 * Look for a place outside a depot where a whole new train can stand.
 * @param owner Owner of the train.
 * @param railtypes Tracks it can use.
 * @param depot The depot.
 * @param cars Number of cars, with the locomotive.
 * @return The way, without a goal if there is not enough track.
 */
static RtsRailPlan RtsFindWayOut(Owner owner, RailTypes railtypes, TileIndex depot, size_t cars)
{
	RtsRailStart start;
	start.owner = owner;
	start.railtypes = railtypes;
	start.tile = depot;
	start.td = DiagDirToDiagTrackdir(GetRailDepotDirection(depot));
	start.length = static_cast<int>(cars) * RTS_CAR_LENGTH;
	start.min_leg = start.length + RTS_CAR_LENGTH;
	return RtsFindRailPath(start, INVALID_TILE, 1);
}

/* ---------------------------------------------------------------------------------------------- */
/* Driving                                                                                          */
/* ---------------------------------------------------------------------------------------------- */

/** Find the way of an armoured train to its destination, and start it. A train that has to reverse brakes first. */
void Squad::PlanTrain()
{
	Train *t = RtsGetTrain(this);
	if (t == nullptr) return;
	if (t->cur_speed > 0 && t->vehstatus.Test(VehState::Stopped)) return; // Still braking to reverse.

	const Train *front = t->GetMovingFront();
	const Train *back = t->GetMovingBack();
	RtsRailStart start;
	start.owner = t->owner;
	start.railtypes = t->compatible_railtypes;
	start.tile = front->tile;
	start.td = front->GetVehicleTrackdir();
	start.length = t->gcache.cached_total_length;
	start.min_leg = 0;
	start.consist = t->index;
	uint here = UINT_MAX;
	for (const Train *v = t; v != nullptr; v = v->Next()) {
		if (v->track == Track::Depot) {
			start.min_leg += v->gcache.cached_veh_length;
		} else {
			here = std::min(here, DistanceManhattan(v->tile, this->dest));
		}
	}
	if (start.min_leg > 0) {
		/* It has to leave the depot first, wherever it goes. */
		start.min_leg += RTS_CAR_LENGTH;
		here = UINT_MAX;
	} else {
		start.back_tile = back->tile;
		start.back_td = ReverseTrackdir(back->GetVehicleTrackdir());
	}

	const RtsRailPlan plan = RtsFindRailPath(start, this->dest, here);
	if (plan.goal == INVALID_TILE || this->train_legs >= RTS_MAX_TRAIN_LEGS) {
		Debug(Facility::Misc, Severity::Debug1, "[rts] tick {}: train {} finds no better place than {}x{}", TimerGameTick::counter, this->index, TileX(front->tile), TileY(front->tile));
		this->Stop();
		return;
	}
	if (plan.reverse && t->cur_speed > 0) {
		t->vehstatus.Set(VehState::Stopped);
		return;
	}

	Debug(Facility::Misc, Severity::Debug1, "[rts] tick {}: train {} drives {} tiles from {}x{}{}{}, goal {}x{}", TimerGameTick::counter, this->index, plan.path.size(),
		TileX(start.tile), TileY(start.tile), plan.reverse ? " backwards" : "", plan.last_leg ? "" : " to reverse", TileX(plan.goal), TileY(plan.goal));
	RtsOnSquadOrderChanged(this);
	this->dest = plan.goal;
	this->path = plan.path;
	this->path_dirs = plan.dirs;
	this->path_pos = 0;
	this->last_leg = plan.last_leg;
	this->train_legs++;
	this->stalled = 0;
	this->state = SquadState::Moving;
	RtsOnSquadOrderChanged(this);
	if (plan.reverse) t->flags.Set(VehicleRailFlag::Reversing);
	t->vehstatus.Reset(VehState::Stopped);
}

/**
 * Follow the planned way: see how far the train is, and stop it at the end.
 * @param t The front of the train.
 */
void Squad::DriveTrain(Train *t)
{
	if (this->state == SquadState::Idle) {
		t->vehstatus.Set(VehState::Stopped);
		return;
	}
	if (this->state != SquadState::Moving) return;
	if (t->flags.Test(VehicleRailFlag::Reversing)) return;

	const Train *front = t->GetMovingFront();
	const uint16_t old_pos = this->path_pos;
	const size_t end = std::min<size_t>(this->path.size(), this->path_pos + 4);
	size_t pos = this->path_pos;
	while (pos < end && this->path[pos] != front->tile) pos++;
	if (pos >= end) {
		/* It went another way, because the tracks changed. */
		this->state = SquadState::NeedPath;
		return;
	}
	if (pos != old_pos) {
		RtsOnSquadOrderChanged(this);
		this->path_pos = static_cast<uint16_t>(pos);
	}

	if (pos + 1 == this->path.size() && RtsRemainingWay(this, front) <= 0) {
		t->vehstatus.Set(VehState::Stopped);
		t->cur_speed = 0;
		t->subspeed = 0;
		t->SetLastSpeed();
		if (this->last_leg) {
			Debug(Facility::Misc, Severity::Debug1, "[rts] tick {}: train {} arrives at {}x{}", TimerGameTick::counter, this->index, TileX(front->tile), TileY(front->tile));
			this->Stop();
		} else {
			this->state = SquadState::NeedPath;
		}
		return;
	}

	/* Something is in the way: wait, and see from time to time whether there is another way. */
	if (t->cur_speed > 0) {
		this->stalled = 0;
	} else if (++this->stalled >= RTS_STALLED_TICKS) {
		this->stalled = 0;
		/* Another train that wants to pass in the opposite direction makes room, or both would wait forever. */
		const Train *blocker = nullptr;
		if (RtsGetGapAhead(t, &blocker) <= RTS_TRAIN_GAP && blocker != nullptr && !RtsIsArmouredCar(blocker)) {
			Train *other = Train::From(const_cast<Train *>(blocker)->First());
			if (other->GetMovingFront() == blocker && other->cur_speed == 0 && !other->vehstatus.Any({VehState::Stopped, VehState::Crashed}) && !other->current_order.IsType(OT_LOADING)) {
				other->flags.Set(VehicleRailFlag::Reversing);
			}
		}
		/* It gives up after a while when an armoured train is parked in the only way, but not when something is only passing by. */
		const Squad *parked = blocker != nullptr && RtsIsArmouredCar(blocker) ? RtsGetTrainSquad(blocker->First()) : nullptr;
		if (this->train_legs > 0 && (parked == nullptr || parked->state != SquadState::Idle)) this->train_legs--;
		this->state = SquadState::NeedPath;
	}
}

/* ---------------------------------------------------------------------------------------------- */
/* Fighting                                                                                         */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Get the first gun of a train.
 * @param sq The train.
 * @return The car, or \c nullptr if it has no guns.
 */
static const Soldier *RtsGetFirstGun(const Squad *sq)
{
	for (SoldierID id : sq->soldiers) {
		const Soldier *s = Soldier::Get(id);
		if (s->type == RtsUnitType::TrainGun) return s;
	}
	return nullptr;
}

/** Carry out an order to attack: drive closer until the target is in range, then stand. */
void Squad::TrainFollowTarget()
{
	const Squad *t = Squad::GetIfValid(this->target);
	int32_t x, y;
	if (t != nullptr) {
		x = t->x;
		y = t->y;
	} else if (this->fire_civ == CivilianID::Invalid() && this->fire_tile == INVALID_TILE) {
		return;
	} else if (!RtsGetFireOrderPoint(this, this->x, this->y, x, y)) {
		/* Destroyed or captured. */
		RtsOnSquadOrderChanged(this);
		this->fire_civ = CivilianID::Invalid();
		this->fire_tile = INVALID_TILE;
		RtsOnSquadOrderChanged(this);
		return;
	}
	if ((TimerGameTick::counter + this->index.base()) % RTS_TRAIN_THINK_INTERVAL != 0) return;

	/* The guns fire from far away, a train without them has to come close. */
	const Soldier *gun = RtsGetFirstGun(this);
	const int64_t range = static_cast<int64_t>(RtsGetWeaponInfo(gun != nullptr ? RtsGetVehicleInfo(gun->type).weapon : this->weapon).range);
	const int64_t distance2 = RtsDistanceSquared(this->x, this->y, x, y);
	const int64_t stop = range * 3 / 4;
	if (distance2 <= stop * stop) {
		if (this->state != SquadState::Idle) this->Stop();
		return;
	}
	const TileIndex goal = RtsTileAt(x, y);
	if (this->state == SquadState::Idle && distance2 > range * range && (TimerGameTick::counter + this->index.base()) % RTS_TRAIN_APPROACH_INTERVAL < RTS_TRAIN_THINK_INTERVAL) this->GoTo(goal);
}

/**
 * Run the shooting of a gun of a train for one tick.
 * @param sq The train.
 * @param s The car.
 * @param standing Does the train stand? The guns cannot aim while it drives.
 */
static void RtsTrainGunTick(Squad *sq, Soldier *s, bool standing)
{
	const RtsVehicleInfo &vi = RtsGetVehicleInfo(s->type);
	const RtsWeaponInfo &wi = RtsGetWeaponInfo(vi.weapon);
	if (s->fire_anim > 0) s->fire_anim--;
	if (s->cooldown > 0) s->cooldown--;
	if (s->turret_wait > 0) s->turret_wait--;

	/* What to shoot at: the ordered target, then what the player pointed at, else what is best. */
	auto get_order = [&](int32_t &x, int32_t &y) {
		return sq->fire_tile != INVALID_TILE && !Squad::IsValidID(sq->target) && RtsGetFireOrderPoint(sq, s->x, s->y, x, y) && RtsIsInArtilleryRange(s->x, s->y, x, y, wi);
	};
	int32_t x, y;
	if (!standing) {
		s->target = SoldierID::Invalid();
	} else if ((TimerGameTick::counter + s->index.base()) % RTS_TRAIN_THINK_INTERVAL == 0) {
		const Soldier *old = Soldier::GetIfValid(s->target);
		const Squad *enemy = Squad::GetIfValid(sq->target);
		if (enemy != nullptr && !RtsCanShellSquad(sq->owner, s->x, s->y, enemy, wi, true)) enemy = nullptr;
		if (enemy == nullptr && !(get_order(x, y) && RtsCanShellPoint(sq->owner, s->x, s->y, x, y, wi))) {
			enemy = RtsFindArtilleryTarget(sq->owner, s->x, s->y, wi, old == nullptr ? SquadID::Invalid() : old->squad);
		}
		s->target = enemy == nullptr ? SoldierID::Invalid() : enemy->soldiers.front();
	}

	const Soldier *t = Soldier::GetIfValid(s->target);
	const Squad *enemy = t == nullptr ? nullptr : Squad::GetIfValid(t->squad);
	bool aiming = false;
	if (enemy != nullptr) {
		const Point middle = RtsGetSquadMiddle(enemy);
		x = middle.x;
		y = middle.y;
		aiming = true;
	} else if (standing) {
		aiming = get_order(x, y);
	}

	const Direction want = aiming ? RtsTurnTowards(s->turret, x - s->x, y - s->y) : s->direction;
	if (want != s->turret) {
		if (s->turret_wait > 0) return;
		s->turret = RtsTurnStep(s->turret, want);
		s->turret_wait = vi.turret_ticks;
		return;
	}
	if (!aiming || s->cooldown > 0 || s->turret_wait > 0) return;

	/* Things may have changed since the gun looked last. */
	const bool can = enemy != nullptr ? RtsCanShellSquad(sq->owner, s->x, s->y, enemy, wi, sq->target == enemy->index) : RtsCanShellPoint(sq->owner, s->x, s->y, x, y, wi);
	if (!can) {
		s->cooldown = RTS_TRAIN_THINK_INTERVAL;
		return;
	}
	RtsFireShell(sq->owner, s->x, s->y, x, y, vi.weapon, enemy == nullptr ? sq->fire_tile : INVALID_TILE);
	s->cooldown = static_cast<uint16_t>(wi.reload + RandomRange(wi.reload_random + 1));
	s->fire_anim = 6;
	const Point muzzle = RtsMuzzle(s);
	RtsAddImpact(RtsEffectType::GunFlash, muzzle.x, muzzle.y, 0);
}

/* ---------------------------------------------------------------------------------------------- */
/* Every tick                                                                                       */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Is a train next to a depot of its company, or a workshop?
 * @param sq The train.
 * @return \c true if it can be repaired here.
 */
static bool RtsIsAtTrainService(const Squad *sq)
{
	constexpr int64_t reach = RTS_TRAIN_SERVICE_TILES * RTS_TILE_UNITS;
	for (const RtsBuilding *b : RtsBuilding::Iterate()) {
		if (b->GetOwner() == sq->owner && b->type == RtsBuildingType::Workshop && b->IsFinished() && b->GetDistanceSquared(sq->x, sq->y) <= reach * reach) return true;
	}
	const TileIndex centre = sq->GetTile();
	for (int dy = -RTS_TRAIN_SERVICE_TILES; dy <= RTS_TRAIN_SERVICE_TILES; dy++) {
		for (int dx = -RTS_TRAIN_SERVICE_TILES; dx <= RTS_TRAIN_SERVICE_TILES; dx++) {
			const TileIndex tile = TileAddWrap(centre, dx, dy);
			if (tile != INVALID_TILE && IsRailDepotTile(tile) && GetTileOwner(tile) == sq->owner) return true;
		}
	}
	return false;
}

/** Run one game tick of an armoured train. */
void Squad::TrainTick()
{
	Train *t = RtsGetTrain(this);
	if (t == nullptr || t->vehstatus.Test(VehState::Crashed)) {
		RtsSetTrainHp(this, 0);
		return;
	}

	this->DriveTrain(t);
	RtsSyncCars(this, t);
	this->UpdateEnemy();
	this->need_posts = false;
	this->TrainFollowTarget();

	const bool standing = this->state == SquadState::Idle && t->cur_speed == 0;
	for (SoldierID id : this->soldiers) {
		Soldier *s = Soldier::Get(id);
		if (s->aboard) {
			/* In a tunnel or depot nobody can shoot. */
			s->target = SoldierID::Invalid();
			s->turret = s->direction;
		} else if (s->type == RtsUnitType::TrainGun) {
			RtsTrainGunTick(this, s, standing);
		} else if (s->type == RtsUnitType::TrainMg) {
			RtsVehicleCombatTick(this, s);
		}
		if (Vehicle *v = Vehicle::GetIfValid(s->car); v != nullptr && v->rts_turret != to_underlying(s->turret)) {
			v->rts_turret = to_underlying(s->turret);
			if (!s->aboard) v->UpdateViewport(true);
		}
		s->UpdateDrawCache();
	}

	Soldier *engine = Soldier::Get(this->soldiers.front());
	if (standing && TimerGameTick::counter % RTS_TRAIN_REPAIR_INTERVAL == 0 && !Squad::IsValidID(this->enemy)) {
		const uint max_hp = RtsGetMaxHp(engine);
		if (engine->IsAlive() && engine->hp < max_hp && RtsIsAtTrainService(this)) RtsSetTrainHp(this, std::min(max_hp, engine->hp + RTS_TRAIN_REPAIR_STEP));
	}
}

/* ---------------------------------------------------------------------------------------------- */
/* Buying                                                                                           */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Pack a list of cars into a number for the network.
 * @param cars The cars without the locomotive.
 * @return The number.
 */
uint32_t RtsPackCars(std::span<const RtsUnitType> cars)
{
	uint32_t packed = 0;
	for (size_t i = 0; i < cars.size(); i++) packed |= (to_underlying(cars[i]) - to_underlying(RtsUnitType::Train)) << (i * RTS_CAR_BITS);
	return packed;
}

/**
 * Get the list of cars from a number.
 * @param cars The number.
 * @return The cars without the locomotive, empty if the number makes no sense.
 */
std::vector<RtsUnitType> RtsUnpackCars(uint32_t cars)
{
	std::vector<RtsUnitType> list;
	for (; cars != 0; cars >>= RTS_CAR_BITS) {
		const uint car = GB(cars, 0, RTS_CAR_BITS);
		if (car == 0 || car >= RTS_CAR_TYPES || list.size() == RTS_MAX_TRAIN_CARS) return {};
		list.push_back(static_cast<RtsUnitType>(to_underlying(RtsUnitType::Train) + car));
	}
	return list;
}

/**
 * Put the locomotive into the middle of the cars, where it is best protected.
 * @param cars The cars without the locomotive.
 * @return The whole train.
 */
std::vector<RtsUnitType> RtsArrangeTrain(std::span<const RtsUnitType> cars)
{
	std::vector<RtsUnitType> train(cars.begin(), cars.end());
	train.insert(train.begin() + (train.size() + 1) / 2, RtsUnitType::Train);
	return train;
}

/**
 * Buy an armoured train. It drives out of the depot at once.
 * @param flags Type of operation.
 * @param depot One of the depots of the company.
 * @param cars The cars without the locomotive, see RtsPackCars().
 * @return The cost of this operation or an error.
 */
CommandCost CmdRtsBuyTrain(DoCommandFlags flags, TileIndex depot, uint32_t cars)
{
	if (depot >= Map::Size() || !IsRailDepotTile(depot)) return CMD_ERROR;
	CommandCost ret = CheckTileOwnership(depot);
	if (ret.Failed()) return ret;
	if (!Company::IsValidID(_current_company)) return CMD_ERROR;

	const std::vector<RtsUnitType> list = RtsUnpackCars(cars);
	if (list.empty()) return CommandCost(STR_ERROR_RTS_TRAIN_NO_CARS);
	const std::vector<RtsUnitType> train = RtsArrangeTrain(list);

	/* The parts of the train need an engine type each. Which one makes no difference, except for the tracks it can use. */
	const RailType rail_type = GetRailType(depot);
	const Engine *engine = nullptr;
	const Engine *wagon = nullptr;
	for (const Engine *e : Engine::IterateType(VehicleType::Train)) {
		const RailVehicleInfo &rvi = e->VehInfo<RailVehicleInfo>();
		if (rvi.railveh_type == RailVehicleType::Wagon) {
			if (wagon == nullptr && IsCompatibleRail(rvi.railtypes, rail_type)) wagon = e;
		} else if (HasPowerOnRail(rvi.railtypes, rail_type)) {
			if (engine == nullptr || (engine->VehInfo<RailVehicleInfo>().engclass != EngineClass::Steam && rvi.engclass == EngineClass::Steam)) engine = e;
		}
	}
	if (engine == nullptr) return CommandCost(STR_ERROR_RTS_TRAIN_WRONG_TRACK);
	if (wagon == nullptr) wagon = engine;

	if (GetFreeUnitNumber(VehicleType::Train) == UINT16_MAX || !Train::CanAllocateItem(train.size())) return CommandCost(STR_ERROR_TOO_MANY_VEHICLES_IN_GAME);
	if (!Squad::CanAllocateItem() || !Soldier::CanAllocateItem(train.size())) return CommandCost(STR_ERROR_RTS_TOO_MANY_UNITS);

	const RtsRailPlan way = RtsFindWayOut(_current_company, GetAllPoweredRailTypes(engine->VehInfo<RailVehicleInfo>().railtypes), depot, train.size());
	if (way.goal == INVALID_TILE) return CommandCost(STR_ERROR_RTS_TRAIN_NO_TRACK);

	if (flags.Test(DoCommandFlag::Execute)) {
		Squad *sq = RtsCreateTrain(_current_company, depot, train, engine, wagon);
		sq->dest = way.goal;
		sq->path = way.path;
		sq->path_dirs = way.dirs;
		sq->path_pos = 0;
		sq->last_leg = true;
		sq->state = SquadState::Moving;
		RtsGetTrain(sq)->vehstatus.Reset(VehState::Stopped);
		RtsOnSquadOrderChanged(sq);
		Debug(Facility::Misc, Severity::Debug1, "[rts] tick {}: {} buys armoured train {} with {} cars", TimerGameTick::counter, _current_company, sq->index, train.size());

		InvalidateWindowData(WindowClass::VehicleDepot, depot);
		InvalidateWindowClassesData(WindowClass::TrainList, 0);
		SetWindowDirty(WindowClass::Company, _current_company);
	}
	return CommandCost(ExpensesType::NewVehicles, RtsGetCarsPrice(cars));
}

/**
 * Get the price of a train.
 * @param cars The cars without the locomotive, see RtsPackCars().
 * @return The price in pounds, with the locomotive.
 */
Money RtsGetCarsPrice(uint32_t cars)
{
	Money price = 0;
	for (RtsUnitType type : RtsArrangeTrain(RtsUnpackCars(cars))) price += RtsGetCarInfo(type).price;
	return price;
}

/**
 * Get the hit points of a train.
 * @param cars The cars without the locomotive, see RtsPackCars().
 * @return The hit points.
 */
uint RtsGetCarsHp(uint32_t cars)
{
	uint hp = 0;
	for (RtsUnitType type : RtsArrangeTrain(RtsUnpackCars(cars))) hp += RtsUnitMaxHp(type);
	return hp;
}
