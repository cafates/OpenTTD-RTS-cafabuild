/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_vehicle.h Military vehicles of the RTS units: tanks, armoured cars, armoured personnel carriers and guns.
 *
 * A vehicle is a squad with a single "soldier", the vehicle itself. So orders, selection,
 * paths, targets, savegames and the network work the same way as for infantry; what is
 * different (driving, turret, armour, passengers, wrecks) is here.
 */

#ifndef RTS_VEHICLE_H
#define RTS_VEHICLE_H

#include "rts_type.h"
#include "../company_type.h"
#include "../direction_type.h"
#include "../core/geometry_type.hpp"

/** Properties of a kind of vehicle. Armour is compared with RtsWeaponInfo::penetration. */
struct RtsVehicleInfo {
	std::string_view name; ///< Name in console commands.
	uint16_t hp; ///< Hit points of an undamaged vehicle.
	uint8_t armour_front; ///< Armour against shots from ahead.
	uint8_t armour_side; ///< Armour against shots from the side.
	uint8_t armour_rear; ///< Armour against shots from behind.
	uint8_t radius; ///< Size for bullets and collisions, in RTS units.
	uint8_t turn_ticks; ///< Ticks to turn the hull by 45 degrees.
	uint8_t turret_ticks; ///< Ticks to turn the turret by 45 degrees.
	int8_t turret_offset; ///< Where the turret sits, from the middle towards the front, in RTS units.
	uint8_t barrel; ///< Distance of the muzzle from the middle of the turret, in RTS units.
	RtsWeapon weapon; ///< The main weapon.
	RtsWeapon second_weapon; ///< Second weapon next to the main one, or RtsWeapon::End.
	bool crushes; ///< Does it flatten trees and run over people?
	uint8_t capacity; ///< Number of soldiers it carries.
	uint16_t deploy_ticks = 0; ///< Guns: ticks from standing still until it can fire.
	uint8_t pack_speed = 1; ///< Guns: packing up is this many times faster than deploying.
};

const RtsVehicleInfo &RtsGetVehicleInfo(RtsUnitType type);
std::optional<RtsUnitType> RtsParseVehicle(std::string_view name);
uint16_t RtsUnitMaxHp(RtsUnitType type);
Direction RtsTurnStep(Direction cur, Direction want);

/** Ticks a wreck stays on the map (about 200 seconds). */
static constexpr uint16_t RTS_WRECK_LIFE = 7400;
/** A wreck burns for this many ticks (about 25 seconds). */
static constexpr uint16_t RTS_WRECK_FIRE_TICKS = 930;
/** Ticks per frame of the fire. */
static constexpr uint16_t RTS_WRECK_FIRE_FRAME_TICKS = 4;

/** A burnt out vehicle. Part of the game state, because soldiers take cover behind it. */
struct RtsWreck {
	int32_t x = 0; ///< X in RTS units.
	int32_t y = 0; ///< Y in RTS units.
	RtsUnitType type = RtsUnitType::Tank; ///< What it was.
	Direction direction = Direction::S; ///< Where the hull points.
	uint16_t life = 0; ///< Ticks until it disappears.

	/** @return Are there flames on it? Only a picture. */
	inline bool IsBurning() const { return this->life > RTS_WRECK_LIFE - RTS_WRECK_FIRE_TICKS; }
};

/** The wrecks, oldest first. */
extern std::vector<RtsWreck> _rts_wrecks;

bool RtsIsBehindWreck(int32_t x, int32_t y, int32_t sx, int32_t sy);
void RtsAddWreck(const Soldier *v);
void RtsWreckTick();
uint32_t RtsWreckChecksum(uint32_t hash);

void RtsCollectMovingVehicles();
bool RtsGetDodgePoint(const Soldier *s, Owner owner, Point &spot);
void RtsVehiclesMeetPeople();
bool RtsHitVehicleUnit(Soldier *v, uint damage, uint penetration, int32_t from_x, int32_t from_y);

std::array<Point, 4> RtsGetGunCrew(const Soldier *v);
void RtsArtilleryCombatTick(Squad *sq, Soldier *v, bool aimed);

Squad *RtsGetPassengers(const Squad *carrier);
bool RtsIsCarrierFree(const Squad *carrier, const Squad *for_squad);
uint RtsGetCarrierPlaces(const Squad *carrier);
uint RtsGetCarrierCapacity(const Squad *carrier);
const Soldier *RtsGetCarrierPart(const Squad *carrier, const Squad *passengers);
void RtsLetPassengersOut(Squad *carrier);

#endif /* RTS_VEHICLE_H */
