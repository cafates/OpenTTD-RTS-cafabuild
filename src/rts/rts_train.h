/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_train.h Armoured trains.
 *
 * An armoured train is two things at once: a real train of the company, which drives on the tracks, and a squad with one
 * "soldier" per car, which takes orders, shoots and gets hit like every other unit. The first soldier is the locomotive,
 * the others are the cars in the order of the train. All of them always have the same hit points: those of the whole train.
 * The parts of the train know what they are from Vehicle::spritenum, which OpenTTD saves and never changes.
 */

#ifndef RTS_TRAIN_H
#define RTS_TRAIN_H

#include "rts_type.h"
#include "../rail_type.h"
#include "../strings_type.h"
#include "../track_type.h"
#include "../vehicle_base.h"

struct Train;

/** Vehicle::spritenum of the locomotive of an armoured train; the other cars follow in the order of #RtsUnitType. OpenTTD does not use these numbers. */
static constexpr uint8_t RTS_CAR_SPRITENUM = 0xE0;
/** Number of kinds of cars, with the locomotive. */
static constexpr uint RTS_CAR_TYPES = to_underlying(RtsUnitType::TrainTroops) - to_underlying(RtsUnitType::Train) + 1;
/** Most cars behind and in front of the locomotive. */
static constexpr uint RTS_MAX_TRAIN_CARS = 6;
/** Bits per car in the parameter of #CmdRtsBuyTrain. */
static constexpr uint RTS_CAR_BITS = 4;

/**
 * Is this kind of unit a car of an armoured train, or its locomotive?
 * @param type The kind of unit.
 * @return \c true if it is.
 */
constexpr bool RtsIsTrainCar(RtsUnitType type)
{
	return type >= RtsUnitType::Train && type <= RtsUnitType::TrainTroops;
}

/**
 * Is this vehicle a part of an armoured train, also of a wrecked one?
 * @param v The vehicle.
 * @return \c true if it is.
 */
inline bool RtsIsArmouredCar(const Vehicle *v)
{
	return v->type == VehicleType::Train && v->spritenum >= RTS_CAR_SPRITENUM && v->spritenum < RTS_CAR_SPRITENUM + RTS_CAR_TYPES;
}

/**
 * Which kind of car is this?
 * @param v A part of an armoured train.
 * @return The kind.
 */
inline RtsUnitType RtsGetCarType(const Vehicle *v)
{
	return static_cast<RtsUnitType>(to_underlying(RtsUnitType::Train) + v->spritenum - RTS_CAR_SPRITENUM);
}

/** What the player needs to know to buy a car. */
struct RtsCarInfo {
	StringID name; ///< Name of the car.
	StringID tooltip; ///< What it is good for.
	uint32_t price; ///< Price in pounds.
	uint16_t weight; ///< Weight in tonnes.
};

const RtsCarInfo &RtsGetCarInfo(RtsUnitType type);
uint16_t RtsGetMaxHp(const Soldier *s);
uint32_t RtsGetTrainPrice(const Squad *sq);
void RtsLoseHp(Soldier *v, uint loss);

/* Hooks in the code of the trains. */
uint16_t RtsGetCarWeight(const Vehicle *v);
uint16_t RtsGetCarPower(const Vehicle *v);
Track RtsChooseTrainTrack(const Train *consist, TileIndex tile, DiagDirection enterdir, TrackBits tracks);
int RtsLimitTrainSpeed(const Train *consist, int max_speed);
bool RtsIsTrackOccupied(const Train *consist);
void RtsCollectArmouredTrains();
void RtsGetCarImage(const Vehicle *v, Direction direction, VehicleSpriteSeq *result);

/** Fastest speed of an armoured train. */
static constexpr uint16_t RTS_TRAIN_SPEED = 112;
/** Tractive effort of the locomotive, see Train::GetTractiveEffort(). */
static constexpr uint8_t RTS_TRAIN_TRACTIVE_EFFORT = 90;

/* Lifetime. */
void RtsWreckTrain(Squad *sq);
void RtsRemoveTrain(Squad *sq);
void RtsTrainsAfterLoad();

/* Buying. */
uint32_t RtsPackCars(std::span<const RtsUnitType> cars);
std::vector<RtsUnitType> RtsUnpackCars(uint32_t cars);
std::vector<RtsUnitType> RtsArrangeTrain(std::span<const RtsUnitType> cars);
Money RtsGetCarsPrice(uint32_t cars);
uint RtsGetCarsHp(uint32_t cars);

void ShowRtsTrainWindow(TileIndex depot);

#endif /* RTS_TRAIN_H */
