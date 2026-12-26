/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rts_type.h Basic types of the RTS units (squads, soldiers and military vehicles). */

#ifndef RTS_TYPE_H
#define RTS_TYPE_H

#include "../core/pool_type.hpp"
#include "../company_type.h"
#include "../tile_type.h"

/** The type of the IDs of squads. */
using SquadID = PoolID<uint16_t, struct SquadIDTag, 64000, 0xFFFF>;

/** The type of the IDs of soldiers. */
using SoldierID = PoolID<uint32_t, struct SoldierIDTag, 0xFF000, 0xFFFFF>;

/** The type of the IDs of civilians. */
using CivilianID = PoolID<uint16_t, struct CivilianIDTag, 64000, 0xFFFF>;

/** The type of the IDs of military buildings. */
using RtsBuildingID = PoolID<uint16_t, struct RtsBuildingIDTag, 64000, 0xFFFF>;

struct Squad;
struct Soldier;
struct Civilian;
struct RtsBuilding;

/** Kinds of units: a squad of infantry, or a single vehicle. */
enum class RtsUnitType : uint8_t {
	Infantry = 0, ///< A squad of soldiers.
	Tank = 1, ///< Tank: thick armour, a gun and a machine gun; flattens trees and runs over people.
	ArmouredCar = 2, ///< Armoured car: fast on roads, thin armour, a machine gun.
	Apc = 3, ///< Armoured personnel carrier: carries a squad, thin armour, a machine gun.
	FieldGun = 4, ///< Towed howitzer, pushed by its crew: cheap, slow, needs time to deploy before it fires.
	SelfPropelledGun = 5, ///< Howitzer on tracks: dear, fast, ready to fire soon after it stops.
	Train = 6, ///< Armoured train, see rts_train.h. As a kind of soldier: its locomotive.
	TrainGun = 7, ///< Car of an armoured train with a howitzer. No squad has this type, nor the ones below.
	TrainMg = 8, ///< Car of an armoured train with machine guns.
	TrainTroops = 9, ///< Car of an armoured train that carries a squad.
	End, ///< End marker.
};

/**
 * Units have their own fixed point coordinates: 1/16 of a world pixel.
 * A tile is TILE_SIZE (16) world pixels, so a tile is 256 x 256 RTS units.
 * Only integer maths is used on them, so all clients compute the same result.
 */
static constexpr int RTS_SUBPIXELS = 16;
/** Size of a tile in RTS units. */
static constexpr int RTS_TILE_UNITS = TILE_SIZE * RTS_SUBPIXELS;

/** Number of soldiers in a squad spawned without an explicit size. */
static constexpr uint8_t RTS_DEFAULT_SQUAD_SIZE = 6;
/** Largest allowed squad. */
static constexpr uint8_t RTS_MAX_SQUAD_SIZE = 12;

/** Hit points of an unhurt soldier. */
static constexpr uint8_t RTS_SOLDIER_HP = 100;

/**
 * Owner of the test enemy squads (console command rts_enemy). They are hostile to every
 * company and nobody can give them orders with the mouse.
 */
static constexpr Owner RTS_HOSTILE_OWNER = OWNER_NONE;

/** Owner of the militia of the towns, and of towns that no company holds yet. */
static constexpr Owner RTS_MILITIA_OWNER = OWNER_TOWN;

/** Weapon of a squad. All soldiers of a squad carry the same weapon; for a vehicle it is the main weapon. */
enum class RtsWeapon : uint8_t {
	Rifle = 0, ///< Rifles: medium range, slow aimed fire.
	Smg = 1, ///< Submachine guns: short range, bursts.
	MachineGun = 2, ///< Machine guns: long range, long bursts, poor accuracy on the move.
	Launcher = 3, ///< Rocket launchers: short range, slow, the infantry weapon against vehicles.
	Engineer = 4, ///< Engineers: carbines, short range; they build and repair the military buildings.
	InfantryEnd, ///< Number of infantry weapons; the weapons after it belong to vehicles.
	TankGun = InfantryEnd, ///< Gun of a tank: explosive shells.
	VehicleMg, ///< Machine gun of a vehicle.
	FieldHowitzer, ///< Towed howitzer: indirect fire, see rts_artillery.h.
	SelfPropelledHowitzer, ///< Howitzer on tracks: indirect fire.
	TrainHowitzer, ///< Howitzer of an armoured train: indirect fire.
	End, ///< End marker.
};

/** Kinds of military buildings. */
enum class RtsBuildingType : uint8_t {
	Barracks = 0, ///< Hires infantry.
	Workshop = 1, ///< Builds vehicles, and repairs those next to it.
	Depot = 2, ///< Heals and refills the squads around it.
	Pillbox = 3, ///< A squad can get in and shoot from the best cover.
	End, ///< End marker.
};

/** What the cargo in the stock of a building is good for. */
enum class RtsStock : uint8_t {
	Price = 0, ///< Makes units cheaper.
	Speed = 1, ///< Makes training shorter.
	End, ///< End marker.
};

/** Units that can be hired. */
enum class RtsHire : uint8_t {
	Rifles = 0, ///< Squad with rifles.
	Smgs = 1, ///< Squad with submachine guns.
	MachineGuns = 2, ///< Squad with machine guns.
	Launchers = 3, ///< Squad with rocket launchers.
	Engineers = 4, ///< Brigade of engineers.
	Tank = 5, ///< Tank.
	ArmouredCar = 6, ///< Armoured car.
	Apc = 7, ///< Armoured personnel carrier.
	FieldGun = 8, ///< Towed howitzer.
	SelfPropelledGun = 9, ///< Howitzer on tracks.
	End, ///< End marker.
};

/** Hit points of an unhurt civilian: a rifle bullet kills, a few bullets of a submachine gun or machine gun too. */
static constexpr uint8_t RTS_CIVILIAN_HP = 20;

/** What a civilian is doing right now. */
enum class CivilianState : uint8_t {
	Walking = 0, ///< Strolling along the streets of the town.
	GoingHome = 1, ///< Done strolling: walks into the next house and disappears.
	Fleeing = 2, ///< Panic: runs away from gunfire and into the next house that is not towards the danger.
	Hiding = 3, ///< Inside a house, invisible, until the shooting stops.
	End, ///< End marker.
};

/** Sounds of the fighting. The order must match _rts_sounds in rts_sound.cpp and SOUNDS in media/baseset/rts/sounds.py. */
enum class RtsSound : uint8_t {
	Rifle, ///< Shot of a rifle.
	Smg, ///< One shot of a submachine gun.
	MachineGun, ///< One shot of a machine gun.
	Pistol, ///< Shot of an engineer.
	Rocket, ///< Launch of a rocket.
	TankGun, ///< Shot of a tank gun.
	HitGround, ///< Bullet in the earth or a tree.
	HitWall, ///< Bullet in a house or another building.
	HitMetal, ///< Bullet on a vehicle.
	HitArmour, ///< Shell or rocket that does not pierce the armour.
	HitBody, ///< Bullet hits a person.
	Explosion, ///< Shell or rocket.
	BigExplosion, ///< A vehicle blows up.
	Collapse, ///< A house comes down.
	FarShot, ///< Shot outside the screen.
	FarBoom, ///< Gun or explosion outside the screen.
	Howitzer, ///< Shot of the artillery.
	Incoming, ///< Shell of the artillery just before it lands.
	End, ///< End marker.
};

/** How far a squad is with riding on a train or road vehicle, see rts_ride.h. */
enum class RtsRideState : uint8_t {
	None = 0, ///< It walks.
	ToStop = 1, ///< On the way to the station.
	Waiting = 2, ///< At the station, waiting for a vehicle.
	Boarding = 3, ///< The seats are taken, the soldiers run to the vehicle.
	Riding = 4, ///< Everybody is inside.
	End, ///< End marker.
};

/** What a squad is doing right now. */
enum class SquadState : uint8_t {
	Idle = 0, ///< Standing still.
	NeedPath = 1, ///< Got a move order, waiting for the pathfinder.
	Moving = 2, ///< Walking along its path.
};

#endif /* RTS_TYPE_H */
