/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_traffic.cpp Military vehicles on roads and railways.
 *
 *  - Cars, buses and trams of everybody wait behind a military vehicle that is in their way, as long as it takes.
 *  - A slow train waits too, for example one that leaves a station. A fast one cannot stop: it rams the
 *    military vehicle, which is destroyed. The train is damaged and breaks down, but it is never destroyed by that.
 *  - Military vehicles let trains pass before they drive onto a track. On the track they stay where they are.
 *
 * The lists here are made anew in every tick from the state of the game, so they are the same on every client.
 */

#include "../stdafx.h"
#include "../core/random_func.hpp"
#include "../debug.h"
#include "../bridge_map.h"
#include "../company_func.h"
#include "../direction_func.h"
#include "../map_func.h"
#include "../news_func.h"
#include "../rail_map.h"
#include "../road_map.h"
#include "../roadveh.h"
#include "../station_map.h"
#include "../strings_func.h"
#include "../train.h"
#include "../tunnelbridge_map.h"
#include "../vehicle_func.h"
#include "../window_func.h"
#include "../timer/timer_game_tick.h"
#include "rts_effects.h"
#include "rts_pathfind.h"
#include "rts_sound.h"
#include "rts_traffic.h"
#include "rts_train.h"
#include "rts_unit.h"
#include "rts_vehicle.h"

#include "table/strings.h"

#include "../safeguards.h"

/** Trains slower than this (km/h) wait for a military vehicle on the track, faster ones ram it. */
static constexpr uint RTS_RAM_SPEED = 25;
/** Cars and trains stop with their middle this far from the hull of a military vehicle (RTS units, 7.5 world pixels). */
static constexpr int RTS_STOP_DISTANCE = 120;
/** A train that stands does not start when a military vehicle is on the track within this distance (RTS units, 3 tiles). */
static constexpr int RTS_START_DISTANCE = 3 * RTS_TILE_UNITS;
/** Vehicles whose middle is closer to that of a military vehicle than this drive on: they are past it already (RTS units). */
static constexpr int RTS_PASSED_DISTANCE = 24;
/** Half of the width of cars and trains (RTS units, 1.5 world pixels). */
static constexpr int RTS_TRAFFIC_HALF_WIDTH = 24;
/** A train hits a hull this far from its middle (RTS units, 4 world pixels). */
static constexpr int RTS_RAM_REACH = 64;
/** Things with a larger difference of height do not meet: one of them is on a bridge (world pixels). */
static constexpr int RTS_TRAFFIC_Z_DIFF = 7;
/** Reliability a train loses when it rams a tank, in percent. */
static constexpr uint RTS_RAM_DAMAGE_TANK = 40;
/** Reliability a train loses when it rams a lighter vehicle, in percent. */
static constexpr uint RTS_RAM_DAMAGE_LIGHT = 20;
/** Hit points an armoured train loses when it rams a tank. */
static constexpr uint RTS_RAM_LOSS_TANK = 150;
/** Hit points an armoured train loses when it rams a lighter vehicle. */
static constexpr uint RTS_RAM_LOSS_LIGHT = 60;
/** Military vehicles look this far along their way for tracks they have to cross at once (tiles). */
static constexpr int RTS_CROSSING_LOOK_AHEAD = 24;
/** Extra time for military vehicles to get off the track in time (ticks). */
static constexpr int RTS_CROSSING_MARGIN = 25;

/** A military vehicle in the way of the traffic. */
struct RtsRoadblock {
	int32_t x; ///< X in RTS units.
	int32_t y; ///< Y in RTS units.
	int z; ///< Height in world pixels.
	int32_t radius; ///< Its size, in RTS units.
	bool on_track; ///< Is it on a railway?
};

/** All military vehicles on the map. Made before the vehicles of the companies move, not part of the game state. */
static std::vector<RtsRoadblock> _rts_roadblocks;

/** The front of a moving train. */
struct RtsMovingTrain {
	int32_t x; ///< X in RTS units.
	int32_t y; ///< Y in RTS units.
	int z; ///< Height in world pixels.
	Point dir; ///< Where it drives, with a length of 256.
	uint speed; ///< Speed in km/h.
};

/** The moving trains. Made before the military vehicles move, not part of the game state. */
static std::vector<RtsMovingTrain> _rts_moving_trains;

/**
 * Can trains drive over a tile (or over the bridge that units use on this tile)?
 * @param tile The tile.
 * @return \c true if there are tracks.
 */
static bool RtsIsTrackTile(TileIndex tile)
{
	switch (GetTileType(tile)) {
		case TileType::Railway: return !IsRailDepotTile(tile);
		case TileType::Road: return IsLevelCrossing(tile);
		case TileType::Station: return HasStationRail(tile);
		case TileType::TunnelBridge: return GetTunnelBridgeTransportType(tile) == TransportType::Rail;
		case TileType::Water: return RtsIsBridgeDeck(tile) && GetTunnelBridgeTransportType(GetSouthernBridgeEnd(tile)) == TransportType::Rail;
		default: return false;
	}
}

/* ---------------------------------------------------------------------------------------------- */
/* Cars and trains wait                                                                             */
/* ---------------------------------------------------------------------------------------------- */

/** Make the list of military vehicles that may block the traffic. Called before the vehicles of the companies move. */
void RtsCollectRoadblocks()
{
	RtsCollectArmouredTrains();
	_rts_roadblocks.clear();
	for (const Squad *sq : Squad::Iterate()) {
		if (!sq->IsVehicle() || sq->type == RtsUnitType::Train || sq->soldiers.empty()) continue;
		const Soldier *v = Soldier::Get(sq->soldiers.front());
		if (!v->IsOnMap()) continue;
		_rts_roadblocks.push_back({ v->x, v->y, RtsGroundPixelZ(v->WorldX(), v->WorldY()), RtsGetVehicleInfo(sq->type).radius, RtsIsTrackTile(v->GetTile()) });
	}
}

/**
 * Is a point right ahead of something that moves?
 * @param dx X of the vector to the point, in RTS units.
 * @param dy Y of the vector to the point, in RTS units.
 * @param dir Direction of the movement, with a length of 256.
 * @param from Smallest distance ahead, in RTS units.
 * @param to Largest distance ahead, in RTS units.
 * @param side Largest distance to the side, in RTS units.
 * @return \c true if it is.
 */
static bool RtsIsAhead(int32_t dx, int32_t dy, const Point &dir, int from, int to, int side)
{
	if (std::abs(dx) > to + side || std::abs(dy) > to + side) return false;
	const int along = (dx * dir.x + dy * dir.y) / 256;
	if (along <= from || along > to) return false;
	return std::abs(dy * dir.x - dx * dir.y) / 256 <= side;
}

/**
 * Does a military vehicle stand right in front of a car or train?
 * @param v The part that drives ahead.
 * @param direction Where it drives.
 * @param starting Is it a train that stands? Then it looks further ahead along the track.
 * @return \c true if it has to stop.
 */
static bool RtsIsBlockedByVehicle(const Vehicle *v, Direction direction, bool starting)
{
	if (v->vehstatus.Test(VehState::Hidden)) return false; // In a tunnel or depot.
	const Point dir = RtsDirectionVector(direction);
	return std::ranges::any_of(_rts_roadblocks, [&](const RtsRoadblock &b) {
		return std::abs(b.z - v->z_pos) <= RTS_TRAFFIC_Z_DIFF &&
			RtsIsAhead(b.x - v->x_pos * RTS_SUBPIXELS, b.y - v->y_pos * RTS_SUBPIXELS, dir, RTS_PASSED_DISTANCE, b.radius + (starting && b.on_track ? RTS_START_DISTANCE : RTS_STOP_DISTANCE), b.radius + RTS_TRAFFIC_HALF_WIDTH);
	});
}

/**
 * Must a car, bus or tram wait because a military vehicle is in its way?
 * @param front The front of the road vehicle.
 * @return \c true if it must.
 */
bool RtsIsRoadVehicleBlocked(const RoadVehicle *front)
{
	return !_rts_roadblocks.empty() && RtsIsBlockedByVehicle(front, front->direction, false);
}

/**
 * Must a train wait because a military vehicle is on the track? Only slow trains can stop in time.
 * @param consist The front engine of the train.
 * @return \c true if it must.
 */
bool RtsIsTrainBlocked(const Train *consist)
{
	if (_rts_roadblocks.empty() || consist->cur_speed >= RTS_RAM_SPEED) return false;
	const Train *front = consist->GetMovingFront();
	return RtsIsBlockedByVehicle(front, front->GetMovingDirection(), consist->cur_speed == 0);
}

/* ---------------------------------------------------------------------------------------------- */
/* Military vehicles wait for trains                                                                */
/* ---------------------------------------------------------------------------------------------- */

/** Make the list of moving trains. Called before the military vehicles move. */
void RtsCollectTrains()
{
	_rts_moving_trains.clear();
	if (_rts_roadblocks.empty()) return;
	for (const Train *t : Train::Iterate()) {
		if (!t->IsFrontEngine() || t->cur_speed == 0 || t->vehstatus.Test(VehState::Crashed)) continue;
		const Train *front = t->GetMovingFront();
		if (front->track == Track::Depot) continue;
		_rts_moving_trains.push_back({ front->x_pos * RTS_SUBPIXELS, front->y_pos * RTS_SUBPIXELS, front->z_pos, RtsDirectionVector(front->GetMovingDirection()), t->cur_speed });
	}
}

/**
 * Will a train be on a tile soon, or is a moving train there now?
 * @param tile The tile.
 * @param ticks How soon.
 * @return \c true if a train comes.
 */
static bool RtsIsTrainComing(TileIndex tile, int ticks)
{
	const int32_t cx = TileX(tile) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2;
	const int32_t cy = TileY(tile) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2;
	const int z = RtsGroundPixelZ(cx / RTS_SUBPIXELS, cy / RTS_SUBPIXELS);
	for (const RtsMovingTrain &t : _rts_moving_trains) {
		/* A train at 128 km/h drives one world pixel per tick. */
		const int64_t reach = static_cast<int64_t>(t.speed) * ticks * RTS_SUBPIXELS / 128 + RTS_TILE_UNITS;
		if (RtsDistanceSquared(t.x, t.y, cx, cy) > reach * reach) continue;
		const int64_t dx = cx - t.x;
		const int64_t dy = cy - t.y;
		if (dx * t.dir.x + dy * t.dir.y < -RTS_TILE_UNITS / 2 * 256) continue; // It drives away.
		/* Tracks climb at most one level per tile. */
		if (std::abs(z - t.z) > static_cast<int>(TILE_HEIGHT) + 1 + static_cast<int>(reach / RTS_TILE_UNITS) * static_cast<int>(TILE_HEIGHT)) continue;
		return true;
	}
	return HasVehicleOnTile(tile, [](const Vehicle *v) {
		return v->type == VehicleType::Train && v->First()->cur_speed > 0 && !v->vehstatus.Any({VehState::Crashed, VehState::Hidden});
	});
}

/**
 * Must a military vehicle wait in front of a track until a train has passed?
 * @param sq The vehicle. It is driving.
 * @return \c true if it should wait.
 */
bool RtsMustWaitForTrain(const Squad *sq)
{
	if (_rts_moving_trains.empty()) return false;
	const TileIndex here = sq->GetTile();
	/* On the track already: get off as fast as possible. */
	if (RtsIsTrackTile(here)) return false;

	/* The next waypoint that is not below the vehicle. */
	int64_t dx = 0;
	int64_t dy = 0;
	for (size_t i = sq->path_pos; i < sq->path.size(); i++) {
		dx = static_cast<int64_t>(TileX(sq->path[i])) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2 - sq->x;
		dy = static_cast<int64_t>(TileY(sq->path[i])) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2 - sq->y;
		if (std::abs(dx) + std::abs(dy) >= RTS_TILE_UNITS / 8) break;
	}
	const int64_t len = static_cast<int64_t>(RtsIntSqrt(static_cast<uint64_t>(dx * dx + dy * dy)));
	if (len == 0) return false;

	const int radius = RtsGetVehicleInfo(sq->type).radius;
	const int speed = RtsWalkSpeed(here, sq->type);
	const int64_t start = radius + RTS_TILE_UNITS / 8;
	TileIndex last = here;
	for (int64_t d = start; d < start + RTS_CROSSING_LOOK_AHEAD * RTS_TILE_UNITS; d += RTS_TILE_UNITS / 4) {
		const TileIndex tile = RtsTileAt(sq->x + static_cast<int32_t>(dx * d / len), sq->y + static_cast<int32_t>(dy * d / len));
		if (tile == last) continue;
		if (!RtsIsTrackTile(tile)) break;
		last = tile;
		/* Until it is on the other side of this tile. */
		if (RtsIsTrainComing(tile, static_cast<int>(d + RTS_TILE_UNITS + 2 * radius) / speed + RTS_CROSSING_MARGIN)) return true;
	}
	return false;
}

/* ---------------------------------------------------------------------------------------------- */
/* Ramming                                                                                          */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Name of a kind of military vehicle.
 * @param type The kind.
 * @return The name.
 */
static StringID RtsGetVehicleString(RtsUnitType type)
{
	switch (type) {
		case RtsUnitType::Tank: return STR_RTS_HIRE_TANK;
		case RtsUnitType::ArmouredCar: return STR_RTS_HIRE_CAR;
		case RtsUnitType::FieldGun: return STR_RTS_HIRE_GUN;
		case RtsUnitType::SelfPropelledGun: return STR_RTS_HIRE_SPG;
		default: return STR_RTS_HIRE_APC;
	}
}

/**
 * A train hits a military vehicle, which is destroyed. The train is damaged and stops for repairs.
 * @param consist The front engine of the train.
 * @param sq The military vehicle.
 * @param v Its only member.
 */
static void RtsRam(Train *consist, const Squad *sq, Soldier *v)
{
	Debug(Facility::Misc, Severity::Debug1, "[rts] tick {}: train {} rams {} (squad {}) at {} km/h", TimerGameTick::counter, consist->index, RtsGetVehicleInfo(sq->type).name, sq->index, consist->cur_speed);
	v->hp = 0; // It blows up at the end of this tick.
	v->MarkDirty();

	/* An armoured train drives on, but it is damaged too. */
	Squad *train = RtsIsArmouredCar(consist) ? Squad::GetIfValid(consist->rts_squad) : nullptr;
	if (train != nullptr) RtsLoseHp(Soldier::Get(train->soldiers.front()), sq->type == RtsUnitType::Tank ? RTS_RAM_LOSS_TANK : RTS_RAM_LOSS_LIGHT);

	const uint loss = 0x10000 * (sq->type == RtsUnitType::Tank ? RTS_RAM_DAMAGE_TANK : RTS_RAM_DAMAGE_LIGHT) / 100;
	consist->reliability = static_cast<uint16_t>(consist->reliability > loss ? consist->reliability - loss : 1);
	consist->cur_speed /= 2;
	if (consist->breakdown_ctr != 1 && train == nullptr) {
		consist->breakdown_ctr = 2; // Breaks down in the next tick.
		consist->breakdown_delay = static_cast<uint8_t>(0x80 + GB(Random(), 0, 7));
	}
	SetWindowDirty(WindowClass::VehicleDetails, consist->index);

	const bool own = consist->owner == _local_company || sq->owner == _local_company;
	RtsPlaySound(RtsSound::HitArmour, v->x, v->y, own, 0);
	AddTileNewsItem(GetEncodedString(STR_NEWS_RTS_TRAIN_RAMS, consist->index, RtsGetVehicleString(sq->type)), own ? NewsType::Accident : NewsType::AccidentOther, v->GetTile());
}

/** Fast trains ram the military vehicles on their track. Called once per tick, after the units moved. */
void RtsTrainsRamVehicles()
{
	if (_rts_roadblocks.empty()) return;
	for (Train *t : Train::Iterate()) {
		if (!t->IsFrontEngine() || t->cur_speed < RTS_RAM_SPEED || t->vehstatus.Test(VehState::Crashed)) continue;
		const Train *front = t->GetMovingFront();
		if (front->vehstatus.Test(VehState::Hidden)) continue;
		const Point dir = RtsDirectionVector(front->GetMovingDirection());
		for (const Squad *sq : Squad::Iterate()) {
			if (!sq->IsVehicle() || sq->type == RtsUnitType::Train || sq->soldiers.empty()) continue;
			Soldier *v = Soldier::Get(sq->soldiers.front());
			if (!v->IsOnMap()) continue;
			const int radius = RtsGetVehicleInfo(sq->type).radius;
			if (!RtsIsAhead(v->x - front->x_pos * RTS_SUBPIXELS, v->y - front->y_pos * RTS_SUBPIXELS, dir, -radius, radius + RTS_RAM_REACH, radius + RTS_TRAFFIC_HALF_WIDTH)) continue;
			if (std::abs(RtsGroundPixelZ(v->WorldX(), v->WorldY()) - front->z_pos) > RTS_TRAFFIC_Z_DIFF) continue;
			RtsRam(t, sq, v);
		}
	}
}
