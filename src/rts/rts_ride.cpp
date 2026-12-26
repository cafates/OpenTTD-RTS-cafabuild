/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_ride.cpp Squads of infantry riding on the ordinary trains and road vehicles of their company.
 *
 * The plan is an estimate: where every vehicle will be is predicted from its orders, the measured times between
 * the stations and the time since it left the last one. Everything that goes wrong later ends in walking:
 * the vehicle does not come, the route is gone, the enemy is at the station, the vehicle does not move.
 *
 * All of this runs in the game loop on every client, so only integer maths is used, and vehicles and squads
 * are always processed in pool order.
 */

#include "../stdafx.h"
#include "../core/random_func.hpp"
#include "../cargotype.h"
#include "../company_base.h"
#include "../debug.h"
#include "../map_func.h"
#include "../roadstop_base.h"
#include "../station_base.h"
#include "../station_map.h"
#include "../vehicle_base.h"
#include "../viewport_func.h"
#include "../timer/timer_game_tick.h"
#include "rts_combat.h"
#include "rts_gui.h"
#include "rts_pathfind.h"
#include "rts_ride.h"
#include "rts_train.h"
#include "rts_unit.h"

#include "../safeguards.h"

/** Shorter walks (in ticks) are not worth a look at the timetable: about 25 tiles over grass. */
static constexpr uint RTS_RIDE_MIN_WALK = 1600;
/** A ride must take at most this much of the time of the walk, in percent. A bus of 1943 needs about 70 % when it does not have to be waited for. */
static constexpr uint RTS_RIDE_MAX_PERCENT = 85;
/** How far ahead (in ticks) vehicles are predicted when the destination cannot be reached on foot: about 9 minutes. */
static constexpr uint RTS_RIDE_HORIZON = 20000;
/** Number of times the best ride is checked with real paths, two per time, before the squad just walks. */
static constexpr uint RTS_RIDE_CHECKS = 4;
/** Most rides for one order. */
static constexpr uint8_t RTS_RIDE_MAX_RIDES = 4;
/** Nobody goes to a station with an enemy this close (in tiles). */
static constexpr uint RTS_RIDE_ENEMY_DISTANCE = 10;
/** Ticks a squad waits longer than planned, about 20 seconds. */
static constexpr uint RTS_RIDE_PATIENCE = 740;
/** Ticks a squad sits in a vehicle that does not move, about 30 seconds. */
static constexpr uint RTS_RIDE_STUCK = 1110;
/** The same for a vehicle that is loading: it may wait for more cargo. */
static constexpr uint RTS_RIDE_STUCK_LOADING = 2220;
/** Ticks until everybody is inside at the latest, about 10 seconds. */
static constexpr uint RTS_RIDE_BOARD_PATIENCE = 370;
/** A soldier this close to the vehicle gets in, in RTS units. */
static constexpr int RTS_RIDE_DOOR = 112;
/** The same for a soldier who cannot get closer, because the stop has a wall around it. */
static constexpr int RTS_RIDE_DOOR_BLOCKED = 2 * RTS_TILE_UNITS;
/** A squad this close to its station (in tiles) runs to a vehicle that is there already. */
static constexpr uint RTS_RIDE_CATCH_DISTANCE = 3;
/** A squad this close to its station (in tiles) makes a new plan when a vehicle leaves without it. */
static constexpr uint RTS_RIDE_MISSED_DISTANCE = 10;
/** How often (in ticks) a squad checks that its ride is still possible. */
static constexpr uint RTS_RIDE_THINK_INTERVAL = 64;
/** Assumed time at a station that was not measured yet, in ticks. */
static constexpr uint RTS_RIDE_DEFAULT_STOP = 200;
/** Average ticks an infantry squad needs for a tile when the path is not known: grass, some roads, some detours. */
static constexpr uint RTS_RIDE_WALK_TICKS = 65;
/** Distance of the soldiers from the middle of the platform or road while they wait, in RTS units. */
static constexpr int RTS_RIDE_WAIT_SIDE = 100;
/** Distance between two soldiers waiting next to each other, in RTS units. */
static constexpr int RTS_RIDE_WAIT_SPACING = 40;

std::map<RtsRideLegKey, RtsRideLeg> _rts_ride_legs;

/* ---------------------------------------------------------------------------------------------- */
/* Vehicles and their seats                                                                         */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Does a part of a vehicle have seats for passengers?
 * @param v The part.
 * @return \c true if it does.
 */
static bool RtsHasSeats(const Vehicle *v)
{
	return v->cargo_cap > 0 && IsCargoInClass(v->cargo_type, CargoClass::Passengers);
}

/**
 * Number of seats that soldiers can take in a part of a vehicle: those of the passengers who stay or have
 * a reservation are taken. Passengers who get out here do not count, so soldiers get in before new passengers.
 * @param v The part.
 * @return Number of free seats.
 */
static uint RtsFreeSeats(const Vehicle *v)
{
	if (!RtsHasSeats(v)) return 0;
	const uint taken = v->cargo.RemainingCount() + v->rts_troops;
	return v->cargo_cap > taken ? v->cargo_cap - taken : 0;
}

/**
 * Number of seats in a vehicle.
 * @param front The front of the vehicle.
 * @param free Count only those that soldiers can take now?
 * @return Number of seats.
 */
static uint RtsCountSeats(const Vehicle *front, bool free)
{
	uint seats = 0;
	for (const Vehicle *v = front; v != nullptr; v = v->Next()) {
		if (RtsHasSeats(v)) seats += free ? RtsFreeSeats(v) : v->cargo_cap;
	}
	return seats;
}

/**
 * Can squads of a company ride on this vehicle?
 * @param v The vehicle.
 * @param owner The company.
 * @param size Number of soldiers.
 * @return \c true for a train or road vehicle in service with enough seats, taken or not.
 */
static bool RtsIsUsable(const Vehicle *v, Owner owner, uint size)
{
	if (v->type != VehicleType::Train && v->type != VehicleType::Road) return false;
	if (v->owner != owner || !v->IsPrimaryVehicle()) return false;
	return !v->vehstatus.Any({VehState::Stopped, VehState::Crashed}) && RtsCountSeats(v, false) >= size;
}

/**
 * The station where a vehicle stops because of an order.
 * @param order The order.
 * @return The station, or StationID::Invalid() for all other orders.
 */
static StationID RtsGetStop(const Order &order)
{
	const bool stops = order.IsType(OT_IMPLICIT) || (order.IsType(OT_GOTO_STATION) && !order.GetNonStopType().Test(OrderNonStopFlag::GoVia));
	if (!stops) return StationID::Invalid();
	const StationID station = order.GetDestination().ToStationID();
	return Station::IsValidID(station) ? station : StationID::Invalid();
}

/**
 * Can people get in where an order stops?
 * @param order The order.
 * @return \c true if they can.
 */
static bool RtsCanGetIn(const Order &order)
{
	return order.IsType(OT_IMPLICIT) || order.GetLoadType() != OrderLoadType::NoLoad;
}

/**
 * Can people get out where an order stops?
 * @param order The order.
 * @return \c true if they can.
 */
static bool RtsCanGetOut(const Order &order)
{
	return order.IsType(OT_IMPLICIT) || order.GetUnloadType() != OrderUnloadType::NoUnload;
}

/**
 * Is a vehicle standing at a station with its doors open?
 * @param v The vehicle.
 * @return The station, or StationID::Invalid().
 */
static StationID RtsGetCurrentStop(const Vehicle *v)
{
	return v->current_order.IsType(OT_LOADING) ? v->last_station_visited : StationID::Invalid();
}

/**
 * Number of the order that a vehicle carries out after the one at the station where it stands.
 * @param v The vehicle.
 * @param orders Its orders, not empty.
 * @return The number.
 */
static size_t RtsGetNextOrder(const Vehicle *v, std::span<const Order> orders)
{
	const size_t cur = v->cur_implicit_order_index < orders.size() ? v->cur_implicit_order_index : 0;
	const StationID here = RtsGetCurrentStop(v);
	return here != StationID::Invalid() && RtsGetStop(orders[cur]) == here ? cur + 1 : cur;
}

/**
 * Does a vehicle stop at a station later on, so that people can get out there?
 * @param v The vehicle.
 * @param to The station.
 * @return \c true if it does.
 */
static bool RtsGoesTo(const Vehicle *v, StationID to)
{
	const std::span<const Order> orders = v->Orders();
	if (orders.empty()) return false;
	const size_t next = RtsGetNextOrder(v, orders);
	for (size_t i = 0; i < orders.size(); i++) {
		const Order &order = orders[(next + i) % orders.size()];
		if (RtsGetStop(order) == to && RtsCanGetOut(order)) return true;
	}
	return false;
}

/** Give the seat of a soldier back. @param s The soldier. */
void RtsFreeSeat(Soldier *s)
{
	if (Vehicle *v = Vehicle::GetIfValid(s->seat); v != nullptr && v->rts_troops > 0) v->rts_troops--;
	s->seat = VehicleID::Invalid();
	s->seated = false;
}

/**
 * Take seats for all soldiers of a squad, in the parts of the vehicle closest to it.
 * @param sq The squad.
 * @param front The front of the vehicle.
 * @return \c false if there is no room; then no seat is taken.
 */
static bool RtsTakeSeats(Squad *sq, Vehicle *front)
{
	uint free = 0;
	std::vector<std::pair<int64_t, Vehicle *>> parts;
	for (Vehicle *v = front; v != nullptr; v = v->Next()) {
		if (RtsFreeSeats(v) == 0) continue;
		free += RtsFreeSeats(v);
		parts.emplace_back(RtsDistanceSquared(sq->x, sq->y, v->x_pos * RTS_SUBPIXELS, v->y_pos * RTS_SUBPIXELS), v);
	}
	if (free < sq->soldiers.size()) return false;
	std::ranges::stable_sort(parts, {}, [](const auto &p) { return p.first; });

	auto part = parts.begin();
	for (SoldierID id : sq->soldiers) {
		while (RtsFreeSeats(part->second) == 0) ++part;
		Soldier *s = Soldier::Get(id);
		s->seat = part->second->index;
		s->seated = false;
		part->second->rts_troops++;
	}
	return true;
}

/**
 * A soldier is in the vehicle now.
 * @param s The soldier.
 */
static void RtsSitDown(Soldier *s)
{
	s->MarkDirty();
	s->coord = {INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN};
	s->seated = true;
	s->aboard = true;
	s->has_post = false;
	s->moving = false;
	s->digging = false;
	s->fire_anim = 0;
	s->burst_left = 0;
	s->target = SoldierID::Invalid();
}

/**
 * Can somebody shoot at this soldier? Those who ride on a train or road vehicle are hit through the vehicle.
 * @param s The soldier.
 * @return \c true if he is alive and can be seen.
 */
bool RtsCanBeShotAt(const Soldier *s)
{
	if (!s->IsAlive()) return false;
	if (!s->seated) return !s->aboard;
	const Vehicle *v = Vehicle::GetIfValid(s->seat);
	return v != nullptr && !v->vehstatus.Any({VehState::Hidden, VehState::Crashed});
}

/**
 * Can somebody shoot at this squad?
 * @param sq The squad.
 * @return \c true if it is on the map, or in a train or road vehicle that can be seen.
 */
bool RtsCanBeShotAt(const Squad *sq)
{
	if (sq->IsAboard()) return false;
	return !sq->IsRiding() || std::ranges::any_of(sq->soldiers, [](SoldierID id) { return RtsCanBeShotAt(Soldier::Get(id)); });
}

/* ---------------------------------------------------------------------------------------------- */
/* Stations                                                                                         */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Call a function for every place at a station where a kind of vehicle stops and people can stand next to it.
 * @param st The station.
 * @param type The kind of vehicle.
 * @param func Called with a walkable tile.
 */
template <typename Tfunc>
static void RtsForAllPlatforms(const Station *st, VehicleType type, Tfunc func)
{
	if (type == VehicleType::Train) {
		if (st->train_station.tile == INVALID_TILE) return;
		for (TileIndex tile : st->train_station) {
			if (st->TileBelongsToRailStation(tile) && RtsIsTileWalkable(tile)) func(tile);
		}
		return;
	}
	for (const RoadStop *rs = st->bus_stops; rs != nullptr; rs = rs->next) {
		const TileIndex tile = RtsNearestWalkableTile(rs->xy, 2);
		if (tile != INVALID_TILE) func(tile);
	}
}

/**
 * The place at a station that is closest to a tile. Places where another squad waits or goes to count as further away.
 * @param st The station.
 * @param type The kind of vehicle.
 * @param to The tile.
 * @param for_squad The squad that wants to wait there, or \c nullptr to ignore the other squads.
 * @return The place, or INVALID_TILE when there is none.
 */
static TileIndex RtsFindPlatform(const Station *st, VehicleType type, TileIndex to, const Squad *for_squad)
{
	std::vector<TileIndex> taken;
	if (for_squad != nullptr) {
		for (const Squad *sq : Squad::Iterate()) {
			if (sq == for_squad || sq->ride_from != st->index) continue;
			if (sq->ride_state == RtsRideState::ToStop) taken.push_back(sq->dest);
			if (sq->ride_state == RtsRideState::Waiting) taken.push_back(sq->GetTile());
		}
	}

	TileIndex best = INVALID_TILE;
	uint best_score = UINT_MAX;
	RtsForAllPlatforms(st, type, [&](TileIndex tile) {
		const uint score = DistanceManhattan(tile, to) + 4 * static_cast<uint>(std::ranges::count(taken, tile));
		/* The list of road stops has no fixed order: the tile decides between equal places. */
		if (score < best_score || (score == best_score && tile < best)) {
			best = tile;
			best_score = score;
		}
	});
	return best;
}

/**
 * Is an enemy so close to a tile that nobody should get in or out there?
 * @param owner The company.
 * @param tile The tile.
 * @return \c true if there is one.
 */
static bool RtsIsEnemyNear(Owner owner, TileIndex tile)
{
	for (const Squad *sq : Squad::Iterate()) {
		if (!sq->IsInside() && RtsAreEnemies(owner, sq->owner) && DistanceMax(sq->GetTile(), tile) <= RTS_RIDE_ENEMY_DISTANCE) return true;
	}
	return false;
}

/* ---------------------------------------------------------------------------------------------- */
/* Planning                                                                                         */
/* ---------------------------------------------------------------------------------------------- */

/** A stop of a vehicle in the future. */
struct RtsFutureStop {
	StationID station; ///< Where.
	uint arrive; ///< Ticks until it is there.
	uint leave; ///< Ticks until it goes on.
	bool get_in; ///< Can people get in?
	bool get_out; ///< Can people get out?
	uint seats; ///< Seats for those who get in.
};

/** A vehicle with its next stops. */
struct RtsFutureVehicle {
	VehicleType type; ///< The kind of vehicle.
	std::vector<RtsFutureStop> stops; ///< The stops, in order.
};

/** A station on the way of a squad that plans a ride. */
struct RtsRidePlace {
	TileIndex in = INVALID_TILE; ///< Where the squad would wait.
	TileIndex out = INVALID_TILE; ///< Where it would get out.
	uint walk_in = UINT_MAX; ///< Ticks to walk to #in, or UINT_MAX if that is not possible.
	uint walk_out = UINT_MAX; ///< Ticks to walk from #out to the destination, or UINT_MAX.
	bool in_exact = false; ///< Is #walk_in from a real path?
	bool out_exact = false; ///< Is #walk_out from a real path?
	std::vector<TileIndex> path{}; ///< The path to #in, when #in_exact.
};

/**
 * Time a vehicle needs between two places when nobody measured it.
 * @param v The vehicle.
 * @param from The first tile.
 * @param to The second tile.
 * @return Number of ticks.
 */
static uint RtsEstimateTravel(const Vehicle *v, TileIndex from, TileIndex to)
{
	/* A vehicle with 100 km/h needs about 21 ticks for a tile. A quarter more for curves, hills and detours. */
	const uint speed = std::max(1, v->GetDisplayMaxSpeed());
	return 60 + DistanceManhattan(from, to) * 2072 * 5 / 4 / speed;
}

/**
 * Predict where a vehicle will stop.
 * @param v The vehicle.
 * @param horizon How far to look ahead, in ticks.
 * @return The stops.
 */
static std::vector<RtsFutureStop> RtsPredictStops(const Vehicle *v, uint horizon)
{
	std::vector<RtsFutureStop> stops;
	const std::span<const Order> orders = v->Orders();
	if (orders.empty()) return stops;
	const uint seats = RtsCountSeats(v, false);

	auto get_leg = [v](StationID from, StationID to) {
		auto it = _rts_ride_legs.find({ from, to, v->type });
		return it != _rts_ride_legs.end() ? it->second : RtsRideLeg{};
	};

	uint t = 0;
	StationID last = v->last_loading_station;
	uint elapsed = 0; // Since it left the last station.
	bool on_the_way = true;
	if (const StationID here = RtsGetCurrentStop(v); here != StationID::Invalid()) {
		const uint stop = get_leg(last, here).stop;
		const uint usual = stop != 0 ? stop : RTS_RIDE_DEFAULT_STOP;
		const uint done = static_cast<uint>(std::max<TimerGameTick::Ticks>(0, v->current_order_time));
		t = usual > done ? usual - done : 0;
		stops.push_back({ here, 0, t, v->current_order.GetLoadType() != OrderLoadType::NoLoad, true, RtsCountSeats(v, true) });
		last = here;
		on_the_way = false;
	} else if (Station::IsValidID(last)) {
		elapsed = static_cast<uint>(std::min<uint64_t>(TimerGameTick::counter - v->last_loading_tick, UINT32_MAX));
	}

	const size_t next = RtsGetNextOrder(v, orders);
	/* Once around at least once, more often when the vehicle is quick. */
	for (size_t i = 0; i < orders.size() * 8 && t < horizon; i++) {
		const Order &order = orders[(next + i) % orders.size()];
		const StationID station = RtsGetStop(order);
		if (station == StationID::Invalid() || station == last) continue;

		const Station *st = Station::Get(station);
		const RtsRideLeg leg = get_leg(last, station);
		uint travel;
		if (on_the_way && (leg.travel == 0 || elapsed >= leg.travel)) {
			travel = RtsEstimateTravel(v, v->tile, st->xy);
		} else if (leg.travel == 0) {
			travel = RtsEstimateTravel(v, Station::IsValidID(last) ? Station::Get(last)->xy : v->tile, st->xy);
		} else {
			travel = leg.travel - (on_the_way ? elapsed : 0);
		}
		on_the_way = false;

		const uint arrive = t + travel;
		t = arrive + (leg.stop != 0 ? leg.stop : RTS_RIDE_DEFAULT_STOP);
		stops.push_back({ station, arrive, t, RtsCanGetIn(order), RtsCanGetOut(order), seats });
		last = station;
	}
	return stops;
}

/**
 * Time to walk along a path.
 * @param from Where the squad stands.
 * @param path The path, tile by tile.
 * @return Number of ticks.
 */
static uint RtsPathTicks(TileIndex from, const std::vector<TileIndex> &path)
{
	if (path.empty()) return 0;
	uint ticks = 0;
	TileIndex last = from;
	for (TileIndex tile : path) {
		const bool diagonal = TileX(tile) != TileX(last) && TileY(tile) != TileY(last);
		ticks += (diagonal ? RTS_TILE_UNITS * 181 / 128 : RTS_TILE_UNITS) / RtsInfantrySpeed(tile);
		last = tile;
	}
	return ticks;
}

/**
 * Time to walk between two tiles, without looking for a path.
 * @param from The first tile.
 * @param to The second tile.
 * @return Number of ticks.
 */
static uint RtsEstimateWalk(TileIndex from, TileIndex to)
{
	const uint dx = Delta(TileX(from), TileX(to));
	const uint dy = Delta(TileY(from), TileY(to));
	const uint longer = std::max(dx, dy);
	return (longer * 10 + std::min(dx, dy) * 4) * RTS_RIDE_WALK_TICKS / 10;
}

/**
 * Look whether a squad gets to its destination clearly faster with a train or road vehicle of its company.
 * If so, the squad gets the plan and the path to the station.
 * @param sq The squad.
 * @param goal The tile it goes to, walkable.
 * @param[in,out] path The path on foot, tile by tile; replaced by the path to the station.
 * @return Number of extra paths that were looked for. Squad::ride_state tells whether there is a plan.
 */
uint RtsPlanRide(Squad *sq, TileIndex goal, std::vector<TileIndex> &path)
{
	if (sq->IsVehicle() || !Company::IsValidID(sq->owner) || sq->rides >= RTS_RIDE_MAX_RIDES) return 0;
	const TileIndex from = sq->GetTile();
	const bool can_walk = path.empty() ? from == goal : path.back() == goal;
	const uint walk = can_walk ? RtsPathTicks(from, path) : UINT_MAX;
	if (walk < RTS_RIDE_MIN_WALK) return 0;
	const uint limit = can_walk ? static_cast<uint>(static_cast<uint64_t>(walk) * RTS_RIDE_MAX_PERCENT / 100) : RTS_RIDE_HORIZON;

	const uint size = static_cast<uint>(sq->soldiers.size());
	std::vector<RtsFutureVehicle> vehicles;
	for (const Vehicle *v : Vehicle::Iterate()) {
		if (!RtsIsUsable(v, sq->owner, size)) continue;
		std::vector<RtsFutureStop> stops = RtsPredictStops(v, limit);
		if (stops.size() >= 2) vehicles.push_back({ v->type, std::move(stops) });
	}
	if (vehicles.empty()) return 0;

	std::map<std::pair<StationID, VehicleType>, RtsRidePlace> places;
	auto get_place = [&](StationID id, VehicleType type) -> RtsRidePlace & {
		auto [it, added] = places.try_emplace({ id, type });
		RtsRidePlace &place = it->second;
		if (!added) return place;
		const Station *st = Station::Get(id);
		place.in = RtsFindPlatform(st, type, from, sq);
		place.out = RtsFindPlatform(st, type, goal, nullptr);
		if (place.in == INVALID_TILE) return place;
		if (!RtsIsEnemyNear(sq->owner, place.in)) place.walk_in = RtsEstimateWalk(from, place.in);
		if (!RtsIsEnemyNear(sq->owner, place.out)) place.walk_out = RtsEstimateWalk(place.out, goal);
		return place;
	};

	/* Squads that wait at a station already, or go there, get in first. */
	std::map<std::pair<StationID, VehicleType>, uint> queues;
	for (const Squad *other : Squad::Iterate()) {
		if (other == sq || other->owner != sq->owner) continue;
		if (other->ride_state != RtsRideState::ToStop && other->ride_state != RtsRideState::Waiting) continue;
		queues[{ other->ride_from, other->ride_type }] += static_cast<uint>(other->soldiers.size());
	}
	auto has_room = [&](const RtsFutureStop &stop, VehicleType type) {
		if (stop.seats < size) return false;
		auto queue = queues.find({ stop.station, type });
		if (queue == queues.end()) return true;
		uint seats = 0;
		for (const RtsFutureVehicle &v : vehicles) {
			if (v.type != type) continue;
			for (const RtsFutureStop &other : v.stops) {
				if (other.station == stop.station && other.get_in && other.leave <= stop.leave) seats += other.seats;
			}
		}
		return seats >= queue->second + size;
	};

	uint searches = 0;
	for (uint check = 0; check <= RTS_RIDE_CHECKS; check++) {
		uint best = limit;
		StationID best_from = StationID::Invalid();
		StationID best_to = StationID::Invalid();
		VehicleType best_type = VehicleType::Invalid;
		uint best_leave = 0;
		for (const RtsFutureVehicle &v : vehicles) {
			/* Get in at the closest station the vehicle calls at after the squad is there; later it can only be the same vehicle. */
			const RtsFutureStop *in = nullptr;
			uint in_walk = UINT_MAX;
			for (const RtsFutureStop &stop : v.stops) {
				if (stop.arrive >= best) break;
				const RtsRidePlace &place = get_place(stop.station, v.type);
				if (in != nullptr && stop.station != in->station && stop.get_out && place.walk_out != UINT_MAX && stop.arrive + place.walk_out < best) {
					best = stop.arrive + place.walk_out;
					best_from = in->station;
					best_to = stop.station;
					best_type = v.type;
					best_leave = in->leave;
				}
				if (stop.get_in && place.walk_in <= stop.leave && place.walk_in < in_walk && has_room(stop, v.type)) {
					in = &stop;
					in_walk = place.walk_in;
				}
			}
		}
		if (best_from == StationID::Invalid()) return searches;

		RtsRidePlace &a = get_place(best_from, best_type);
		RtsRidePlace &b = get_place(best_to, best_type);
		if (!a.in_exact || !b.out_exact) {
			if (check == RTS_RIDE_CHECKS) return searches;
			if (!a.in_exact) {
				a.path = RtsFindPath(from, a.in);
				a.walk_in = (a.path.empty() ? from == a.in : a.path.back() == a.in) ? RtsPathTicks(from, a.path) : UINT_MAX;
				a.in_exact = true;
				searches++;
			}
			if (!b.out_exact) {
				const std::vector<TileIndex> out = RtsFindPath(b.out, goal);
				b.walk_out = (out.empty() ? b.out == goal : out.back() == goal) ? RtsPathTicks(b.out, out) : UINT_MAX;
				b.out_exact = true;
				searches++;
			}
			continue;
		}

		/* A quarter more than expected; then the squad thinks again. */
		const uint wait = (best_leave - a.walk_in) * 5 / 4 + RTS_RIDE_PATIENCE;

		sq->ride_state = RtsRideState::ToStop;
		sq->ride_goal = sq->dest;
		sq->ride_from = best_from;
		sq->ride_to = best_to;
		sq->ride_type = best_type;
		sq->ride_vehicle = VehicleID::Invalid();
		sq->ride_wait = 0;
		sq->ride_limit = static_cast<uint16_t>(std::min<uint>(wait, UINT16_MAX));
		sq->ride_leave = false;
		sq->rides++;
		sq->dest = a.in;
		path = std::move(a.path);
		Debug(Facility::Misc, Severity::Debug1, "[rts] tick {}: squad {} rides from station {} to {}: {} ticks to the station, vehicle leaves in {}, there in {}, on foot {}", TimerGameTick::counter,
			sq->index, best_from, best_to, a.walk_in, best_leave, best, can_walk ? static_cast<int64_t>(walk) : -1);
		return searches;
	}
	return searches;
}

/* ---------------------------------------------------------------------------------------------- */
/* The ride                                                                                         */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Forget the ride, but keep the seats. Call RtsOnSquadOrderChanged() before and after.
 * @param sq The squad.
 */
static void RtsForgetRide(Squad *sq)
{
	sq->ride_state = RtsRideState::None;
	sq->ride_goal = INVALID_TILE;
	sq->ride_from = StationID::Invalid();
	sq->ride_to = StationID::Invalid();
	sq->ride_type = VehicleType::Invalid;
	sq->ride_vehicle = VehicleID::Invalid();
	sq->ride_wait = 0;
	sq->ride_limit = 0;
	sq->ride_leave = false;
}

/**
 * The soldiers get out of the vehicle, or stop running to it. The ride is over.
 * @param sq The squad.
 */
static void RtsGetOut(Squad *sq)
{
	const bool was_inside = sq->IsRiding();
	for (SoldierID id : sq->soldiers) {
		Soldier *s = Soldier::Get(id);
		const bool seated = s->seated;
		if (seated) {
			if (const Vehicle *v = Vehicle::GetIfValid(s->seat); v != nullptr) {
				s->x = v->x_pos * RTS_SUBPIXELS;
				s->y = v->y_pos * RTS_SUBPIXELS;
			}
		}
		RtsFreeSeat(s);
		if (!seated) continue;
		s->aboard = false;
		s->has_post = false;
		s->direction = sq->facing;
		s->cooldown = static_cast<uint16_t>(RandomRange(RtsGetWeaponInfo(sq->weapon).reload / 2 + 1));
	}

	if (was_inside) {
		/* The squad gathers at the nearest place where it can stand. */
		TileIndex tile = INVALID_TILE;
		const TileIndex here = Soldier::Get(sq->soldiers.front())->GetTile();
		for (uint radius : { 4, 32 }) {
			tile = RtsNearestWalkableTile(here, radius);
			if (tile != INVALID_TILE) break;
		}
		if (tile == INVALID_TILE) tile = here;
		sq->x = sq->seg_x = TileX(tile) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2;
		sq->y = sq->seg_y = TileY(tile) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2;
		sq->enemy = SquadID::Invalid();
	}
	for (SoldierID id : sq->soldiers) {
		Soldier *s = Soldier::Get(id);
		if (!RtsIsTileWalkable(s->GetTile())) {
			s->x = sq->x;
			s->y = sq->y;
		}
		s->UpdateDrawCache();
	}
	RtsForgetRide(sq);
}

/**
 * The ride is over: go on to the destination, or stay when there is none.
 * @param sq The squad.
 * @param dest The destination, or INVALID_TILE.
 * @param seek_ride May the squad look for another ride?
 */
static void RtsGoOn(Squad *sq, TileIndex dest, bool seek_ride)
{
	if (dest == INVALID_TILE) {
		sq->Stop();
		return;
	}
	sq->GoTo(dest);
	sq->seek_ride = seek_ride;
}

/**
 * The plan failed before the squad was inside, or the vehicle lets it out: go on without it.
 * @param sq The squad.
 * @param seek_ride May the squad look for another ride?
 */
static void RtsEndRide(Squad *sq, bool seek_ride)
{
	RtsOnSquadOrderChanged(sq);
	const TileIndex dest = sq->GetOrderTile();
	const uint8_t rides = sq->rides;
	if (sq->ride_state >= RtsRideState::Boarding) {
		RtsGetOut(sq);
	} else {
		RtsForgetRide(sq);
	}
	Debug(Facility::Misc, Severity::Debug1, "[rts] tick {}: squad {} ends its ride at {}x{}{}", TimerGameTick::counter, sq->index, TileX(sq->GetTile()), TileY(sq->GetTile()), seek_ride ? "" : ", walks on");
	RtsGoOn(sq, dest, seek_ride);
	sq->rides = rides;
	RtsOnSquadOrderChanged(sq);
}

/**
 * There is a new order. A squad that is inside gets out at the next stop, otherwise the ride is off.
 * Call RtsOnSquadOrderChanged() before and after.
 * @param sq The squad.
 */
void RtsCancelRide(Squad *sq)
{
	sq->seek_ride = false;
	sq->rides = 0;
	switch (sq->ride_state) {
		case RtsRideState::None:
			return;
		case RtsRideState::Riding:
			sq->ride_leave = true;
			sq->ride_goal = INVALID_TILE;
			sq->dest = INVALID_TILE;
			return;
		case RtsRideState::Boarding:
			RtsGetOut(sq);
			return;
		default:
			RtsForgetRide(sq);
			return;
	}
}

/**
 * Is the plan of a squad on its way to a vehicle still good?
 * @param sq The squad.
 * @return \c false if the route is gone or an enemy is at a station.
 */
static bool RtsIsPlanGood(const Squad *sq)
{
	const Station *from = Station::GetIfValid(sq->ride_from);
	const Station *to = Station::GetIfValid(sq->ride_to);
	if (from == nullptr || to == nullptr) return false;

	const TileIndex out = RtsFindPlatform(to, sq->ride_type, sq->GetOrderTile(), nullptr);
	if (out == INVALID_TILE || RtsIsEnemyNear(sq->owner, out)) return false;
	if (sq->ride_state == RtsRideState::ToStop && RtsIsEnemyNear(sq->owner, sq->dest != INVALID_TILE ? sq->dest : sq->GetTile())) return false;

	for (const Vehicle *v : Vehicle::Iterate()) {
		if (v->type != sq->ride_type || !RtsIsUsable(v, sq->owner, static_cast<uint>(sq->soldiers.size()))) continue;
		const bool calls = std::ranges::any_of(v->Orders(), [sq](const Order &order) { return RtsGetStop(order) == sq->ride_from && RtsCanGetIn(order); });
		if (calls && RtsGoesTo(v, sq->ride_to)) return true;
	}
	return false;
}

/**
 * Is a squad at its station? The place where it wanted to wait may be blocked, so look at the others too.
 * @param sq The squad.
 * @return \c true if it is close enough to run to a vehicle.
 */
static bool RtsIsAtStation(const Squad *sq)
{
	const Station *st = Station::GetIfValid(sq->ride_from);
	if (st == nullptr) return false;
	bool close = false;
	const TileIndex here = sq->GetTile();
	RtsForAllPlatforms(st, sq->ride_type, [&](TileIndex tile) { close |= DistanceMax(tile, here) <= RTS_RIDE_CATCH_DISTANCE; });
	return close;
}

/**
 * Get into a vehicle at the station that goes where the squad wants to, if there is one with room.
 * @param sq The squad.
 * @return \c true if the squad took its seats.
 */
static bool RtsTryBoard(Squad *sq)
{
	const Station *st = Station::Get(sq->ride_from);
	for (Vehicle *v : st->loading_vehicles) {
		if (v->type != sq->ride_type || !RtsIsUsable(v, sq->owner, static_cast<uint>(sq->soldiers.size()))) continue;
		if (RtsGetCurrentStop(v) != st->index || v->current_order.GetLoadType() == OrderLoadType::NoLoad) continue;
		if (!RtsGoesTo(v, sq->ride_to) || !RtsTakeSeats(sq, v)) continue;

		if (sq->state != SquadState::Idle) sq->Stop();
		sq->ClearPosts();
		sq->ride_state = RtsRideState::Boarding;
		sq->ride_vehicle = v->index;
		sq->ride_wait = 0;
		return true;
	}
	return false;
}

/**
 * Everybody is inside, or jumps in now because the vehicle leaves.
 * @param sq The squad.
 */
static void RtsStartRiding(Squad *sq)
{
	RtsOnSquadOrderChanged(sq);
	for (SoldierID id : sq->soldiers) {
		Soldier *s = Soldier::Get(id);
		if (!s->seated) RtsSitDown(s);
	}
	sq->ride_state = RtsRideState::Riding;
	sq->state = SquadState::Idle;
	sq->dest = sq->ride_goal;
	sq->ride_goal = INVALID_TILE;
	sq->ride_wait = 0;
	sq->enemy = SquadID::Invalid();
	sq->need_posts = false;
	RtsOnSquadOrderChanged(sq);
	Debug(Facility::Misc, Severity::Debug1, "[rts] tick {}: squad {} is inside vehicle {}", TimerGameTick::counter, sq->index, sq->ride_vehicle);
}

/**
 * The squad is where its vehicle is.
 * @param sq The squad.
 * @param front The front of the vehicle.
 * @return \c false if a part with soldiers does not belong to this vehicle any more.
 */
static bool RtsRideAlong(Squad *sq, const Vehicle *front)
{
	for (SoldierID id : sq->soldiers) {
		Soldier *s = Soldier::Get(id);
		const Vehicle *v = Vehicle::GetIfValid(s->seat);
		if (v == nullptr || v->First() != front) return false;
		s->x = v->x_pos * RTS_SUBPIXELS;
		s->y = v->y_pos * RTS_SUBPIXELS;
		s->z = v->z_pos;
		s->screen = RtsToScreen(s->x, s->y, v->z_pos * RTS_SUBPIXELS);
	}
	const Soldier *first = Soldier::Get(sq->soldiers.front());
	sq->x = sq->seg_x = first->x;
	sq->y = sq->seg_y = first->y;
	return true;
}

/**
 * Run the ride of a squad for one tick.
 * @param sq The squad.
 * @return \c true if the squad is inside a vehicle, so it does nothing else.
 */
bool RtsRideTick(Squad *sq)
{
	const bool think = (TimerGameTick::counter + sq->index.base()) % RTS_RIDE_THINK_INTERVAL == 0;

	switch (sq->ride_state) {
		case RtsRideState::ToStop:
		case RtsRideState::Waiting:
			if (!Station::IsValidID(sq->ride_from) || (think && !RtsIsPlanGood(sq))) {
				RtsEndRide(sq, true);
				return false;
			}
			if (sq->ride_state == RtsRideState::ToStop) {
				if (sq->state == SquadState::NeedPath || (sq->state == SquadState::Moving && DistanceMax(sq->GetTile(), sq->dest) > RTS_RIDE_CATCH_DISTANCE)) return false;
				if (RtsTryBoard(sq)) return false;
				if (sq->state != SquadState::Idle) return false;
				if (!RtsIsAtStation(sq)) {
					RtsEndRide(sq, false);
					return false;
				}
				sq->ride_state = RtsRideState::Waiting;
				return false;
			}
			sq->ride_wait++;
			if (sq->ride_wait >= sq->ride_limit) {
				/* It is late. Wait for it only if it is close now. */
				RtsEndRide(sq, true);
				return false;
			}
			RtsTryBoard(sq);
			return false;

		case RtsRideState::Boarding: {
			const Vehicle *front = Vehicle::GetIfValid(sq->ride_vehicle);
			const bool same = front != nullptr && std::ranges::all_of(sq->soldiers, [front](SoldierID id) {
				const Vehicle *v = Vehicle::GetIfValid(Soldier::Get(id)->seat);
				return v != nullptr && v->First() == front;
			});
			if (!same) {
				RtsEndRide(sq, true);
				return false;
			}
			sq->ride_wait++;
			const bool all = std::ranges::all_of(sq->soldiers, [](SoldierID id) { return Soldier::Get(id)->seated; });
			if (!all && sq->ride_wait < RTS_RIDE_BOARD_PATIENCE && RtsGetCurrentStop(front) == sq->ride_from) return false;
			RtsStartRiding(sq);
			RtsRideAlong(sq, front);
			return true;
		}

		case RtsRideState::Riding: {
			const Vehicle *front = Vehicle::GetIfValid(sq->ride_vehicle);
			if (front == nullptr || !RtsRideAlong(sq, front)) {
				/* Sold, or put together differently in the depot. */
				RtsEndRide(sq, !sq->ride_leave || sq->seek_ride);
				return false;
			}

			const StationID stop = RtsGetCurrentStop(front);
			if (stop != StationID::Invalid() && (stop == sq->ride_to || sq->ride_leave || !RtsGoesTo(front, sq->ride_to))) {
				RtsEndRide(sq, !sq->ride_leave || sq->seek_ride);
				return false;
			}

			/* Not in a tunnel: nobody can get out there. */
			const bool in_tunnel = front->vehstatus.Test(VehState::Hidden) && !front->IsInDepot();
			sq->ride_wait = front->cur_speed == 0 ? sq->ride_wait + 1 : 0;
			if (!in_tunnel && sq->ride_wait >= (stop != StationID::Invalid() ? RTS_RIDE_STUCK_LOADING : RTS_RIDE_STUCK)) {
				RtsEndRide(sq, false);
				return false;
			}
			return true;
		}

		default:
			return false;
	}
}

/**
 * Where a soldier of a squad that waits for a vehicle or gets into it should be.
 * Those who wait stand on both sides of the platform or road, not in the middle.
 * @param sq The squad.
 * @param s The soldier.
 * @return Position in RTS units.
 */
Point RtsGetRideSpot(const Squad *sq, const Soldier *s)
{
	if (sq->ride_state == RtsRideState::Boarding) {
		const Vehicle *v = Vehicle::GetIfValid(s->seat);
		return v != nullptr ? Point{ v->x_pos * RTS_SUBPIXELS, v->y_pos * RTS_SUBPIXELS } : Point{ s->x, s->y };
	}

	const TileIndex tile = sq->GetTile();
	Axis axis;
	if (IsTileType(tile, TileType::Station) && HasStationRail(tile)) {
		axis = GetRailStationAxis(tile);
	} else if (IsDriveThroughStopTile(tile)) {
		axis = GetDriveThroughStopAxis(tile);
	} else {
		return sq->GetWalkableFormationSpot(s->slot);
	}
	const int in_row = (static_cast<int>(sq->soldiers.size()) + 1) / 2;
	const int along = (2 * (s->slot / 2) - (in_row - 1)) * RTS_RIDE_WAIT_SPACING / 2;
	const int across = s->slot % 2 == 0 ? RTS_RIDE_WAIT_SIDE : -RTS_RIDE_WAIT_SIDE;
	const int cx = TileX(tile) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2;
	const int cy = TileY(tile) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2;
	return axis == Axis::X ? Point{ cx + along, cy + across } : Point{ cx + across, cy + along };
}

/**
 * Let a soldier who runs to a vehicle get in when he is there. Called after he moved in this tick.
 * @param sq The squad.
 * @param s The soldier.
 * @return \c true if he is inside now.
 */
bool RtsRideSoldierTick(const Squad *sq, Soldier *s)
{
	if (sq->ride_state != RtsRideState::Boarding) return false;
	const Point door = RtsGetRideSpot(sq, s);
	const int64_t reach = s->moving ? RTS_RIDE_DOOR : RTS_RIDE_DOOR_BLOCKED;
	if (RtsDistanceSquared(s->x, s->y, door.x, door.y) > reach * reach) return false;
	RtsSitDown(s);
	return true;
}

/* ---------------------------------------------------------------------------------------------- */
/* What happens to the vehicles                                                                     */
/* ---------------------------------------------------------------------------------------------- */

/**
 * A vehicle starts loading at Vehicle::last_station_visited: remember how long it took from the last station.
 * @param v The front of the vehicle.
 * @param travel_time Ticks since it left Vehicle::last_loading_station.
 */
void RtsOnVehicleArrives(const Vehicle *v, uint32_t travel_time)
{
	if (v->type != VehicleType::Train && v->type != VehicleType::Road) return;
	if (v->last_loading_station == StationID::Invalid() || v->last_loading_station == v->last_station_visited) return;
	RtsRideLeg &leg = _rts_ride_legs[{ v->last_loading_station, v->last_station_visited, v->type }];
	leg.travel = leg.travel == 0 ? std::max(1U, travel_time) : static_cast<uint32_t>((3 * static_cast<uint64_t>(leg.travel) + travel_time) / 4);
}

/**
 * A vehicle is about to leave Vehicle::last_station_visited: remember how long it stood there.
 * Squads that wanted to get in but had no seats, or came too late, make a new plan.
 * @param v The front of the vehicle.
 */
void RtsOnVehicleLeaves(const Vehicle *v)
{
	if (v->type != VehicleType::Train && v->type != VehicleType::Road) return;
	const Station *here = Station::GetIfValid(v->last_station_visited);
	for (Squad *sq : Squad::Iterate()) {
		if (here == nullptr || sq->owner != v->owner || sq->ride_type != v->type || sq->ride_from != here->index) continue;
		const bool missed = sq->ride_state == RtsRideState::ToStop && sq->dest != INVALID_TILE && DistanceMax(sq->GetTile(), sq->dest) <= RTS_RIDE_MISSED_DISTANCE;
		if ((missed || sq->ride_state == RtsRideState::Waiting) && RtsGoesTo(v, sq->ride_to)) RtsEndRide(sq, true);
	}
	auto it = _rts_ride_legs.find({ v->last_loading_station, v->last_station_visited, v->type });
	/* The time only starts at the arrival when the stop is one of the orders. */
	if (it == _rts_ride_legs.end() || !v->current_order.GetNonStopType().Any()) return;
	const uint32_t time = static_cast<uint32_t>(std::max<TimerGameTick::Ticks>(1, v->current_order_time));
	it->second.stop = it->second.stop == 0 ? time : static_cast<uint32_t>((3 * static_cast<uint64_t>(it->second.stop) + time) / 4);
}

/**
 * Must a vehicle wait at the station, because soldiers are running to it?
 * @param front The front of the vehicle.
 * @return \c true if it must.
 */
bool RtsIsBoarding(const Vehicle *front)
{
	bool troops = false;
	for (const Vehicle *v = front; v != nullptr && !troops; v = v->Next()) troops = v->rts_troops > 0;
	if (!troops) return false;
	for (const Squad *sq : Squad::Iterate()) {
		if (sq->ride_state == RtsRideState::Boarding && sq->ride_vehicle == front->index) return true;
	}
	return false;
}

/**
 * A vehicle crashes or is destroyed: half of the soldiers inside die, the others get out and walk on.
 * @param front The front of the vehicle.
 * @return Number of soldiers who died.
 */
uint RtsOnVehicleCrash(const Vehicle *front)
{
	/* An armoured train that hits another train or falls from a bridge is lost like in a fight. */
	if (RtsIsArmouredCar(front)) {
		if (Squad *sq = Squad::GetIfValid(front->rts_squad); sq != nullptr) RtsLoseHp(Soldier::Get(sq->soldiers.front()), UINT16_MAX);
		return 0;
	}

	uint killed = 0;
	for (Squad *sq : Squad::Iterate()) {
		if (sq->ride_vehicle != front->index || sq->ride_state < RtsRideState::Boarding) continue;

		std::vector<Soldier *> inside;
		for (SoldierID id : sq->soldiers) {
			Soldier *s = Soldier::Get(id);
			if (s->seated && s->IsAlive()) inside.push_back(s);
		}
		/* The odd one out is lucky or not. */
		const uint size = static_cast<uint>(inside.size());
		uint deaths = size == 0 ? 0 : (size + RandomRange(2)) / 2;
		killed += deaths;
		for (; deaths > 0; deaths--) {
			const uint i = RandomRange(static_cast<uint32_t>(inside.size()));
			inside[i]->hp = 0;
			inside.erase(inside.begin() + i);
		}
		RtsEndRide(sq, false);
	}
	return killed;
}

/**
 * A vehicle or a part of it is about to be deleted: nobody disappears with it.
 * @param v The vehicle.
 */
void RtsOnVehicleRemoved(const Vehicle *v)
{
	/* Only when a whole company disappears: its armoured trains go with it. */
	if (Squad *sq = Squad::GetIfValid(v->rts_squad); sq != nullptr) {
		for (SoldierID id : sq->soldiers) {
			Soldier *s = Soldier::Get(id);
			if (s->car == v->index) s->car = VehicleID::Invalid();
		}
	}

	if (v->rts_troops == 0 && !v->IsPrimaryVehicle()) return;
	for (Squad *sq : Squad::Iterate()) {
		if (sq->ride_state < RtsRideState::Boarding) continue;
		if (sq->ride_vehicle == v->index || std::ranges::any_of(sq->soldiers, [v](SoldierID id) { return Soldier::Get(id)->seat == v->index; })) RtsEndRide(sq, true);
	}
}

/* ---------------------------------------------------------------------------------------------- */
/* Housekeeping                                                                                     */
/* ---------------------------------------------------------------------------------------------- */

/** Forget the times between stations that do not exist any more. */
void RtsRideDailyLoop()
{
	std::erase_if(_rts_ride_legs, [](const auto &leg) { return !Station::IsValidID(leg.first.from) || !Station::IsValidID(leg.first.to); });
}

/**
 * Mix the measured times into the network checksum.
 * @param hash The checksum so far (FNV-1a).
 * @return The new checksum.
 */
uint32_t RtsRideChecksum(uint32_t hash)
{
	for (const auto &[key, leg] : _rts_ride_legs) {
		for (uint32_t v : { static_cast<uint32_t>(key.from.base()), static_cast<uint32_t>(key.to.base()), leg.travel, leg.stop }) {
			hash ^= v;
			hash *= 16777619U;
		}
	}
	return hash;
}

/** Count the taken seats after loading a game, and end rides that make no sense (damaged savegame). */
void RtsRideAfterLoad()
{
	for (Soldier *s : Soldier::Iterate()) {
		Vehicle *v = Vehicle::GetIfValid(s->seat);
		if (v != nullptr && Squad::Get(s->squad)->ride_state >= RtsRideState::Boarding) {
			v->rts_troops++;
		} else {
			s->seat = VehicleID::Invalid();
			s->seated = false;
		}
		if (s->seated) s->aboard = true;
	}
	for (Squad *sq : Squad::Iterate()) {
		if (sq->ride_state >= RtsRideState::End) RtsForgetRide(sq);
		if (sq->ride_goal != INVALID_TILE && sq->ride_goal >= Map::Size()) sq->ride_goal = INVALID_TILE;
	}
}
