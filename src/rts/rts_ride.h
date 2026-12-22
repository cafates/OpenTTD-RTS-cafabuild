/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_ride.h Squads of infantry riding on the ordinary trains and road vehicles of their company.
 *
 * A squad with a move order rides by itself when that brings it to its destination clearly faster:
 *  - Squad::PlanPath() asks RtsPlanRide(), which predicts where the vehicles of the company will be from their orders
 *    and from the measured times between the stations (#_rts_ride_legs);
 *  - the squad walks to the station, waits there, gets in (every soldier takes a seat of a passenger),
 *    and gets out at the other station. Then the order goes on from there.
 */

#ifndef RTS_RIDE_H
#define RTS_RIDE_H

#include "rts_type.h"
#include "../station_type.h"
#include "../vehicle_type.h"
#include "../core/geometry_type.hpp"

struct Vehicle;

/** Two stations and the kind of vehicle that goes from the first to the second without a stop between them. */
struct RtsRideLegKey {
	StationID from = StationID::Invalid(); ///< Where the vehicles come from.
	StationID to = StationID::Invalid(); ///< Where they go.
	VehicleType type = VehicleType::Invalid; ///< The kind of vehicle.

	auto operator<=>(const RtsRideLegKey &) const = default;
};

/** Measured times of the vehicles on a leg, averages that follow the latest vehicles. */
struct RtsRideLeg {
	uint32_t travel = 0; ///< Ticks from the departure to the arrival.
	uint32_t stop = 0; ///< Ticks that vehicles stand at the second station; 0 when no vehicle left it yet.
};

extern std::map<RtsRideLegKey, RtsRideLeg> _rts_ride_legs;

uint RtsPlanRide(Squad *sq, TileIndex goal, std::vector<TileIndex> &path);
bool RtsRideTick(Squad *sq);
bool RtsRideSoldierTick(const Squad *sq, Soldier *s);
Point RtsGetRideSpot(const Squad *sq, const Soldier *s);
void RtsCancelRide(Squad *sq);
void RtsFreeSeat(Soldier *s);
bool RtsCanBeShotAt(const Soldier *s);
bool RtsCanBeShotAt(const Squad *sq);

void RtsOnVehicleArrives(const Vehicle *v, uint32_t travel_time);
void RtsOnVehicleLeaves(const Vehicle *v);
bool RtsIsBoarding(const Vehicle *front);
uint RtsOnVehicleCrash(const Vehicle *front);
void RtsOnVehicleRemoved(const Vehicle *v);

void RtsRideDailyLoop();
uint32_t RtsRideChecksum(uint32_t hash);
void RtsRideAfterLoad();

void RtsUpdateRidePaths();
void RtsDrawRidePaths(const struct Viewport &vp);

#endif /* RTS_RIDE_H */
