/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rts_unit.h Squads and soldiers: the RTS units walking on the map. */

#ifndef RTS_UNIT_H
#define RTS_UNIT_H

#include "rts_type.h"
#include "../company_type.h"
#include "../direction_type.h"
#include "../station_type.h"
#include "../town_type.h"
#include "../vehicle_type.h"
#include "../core/geometry_type.hpp"

struct Train;

using SquadPool = Pool<Squad, SquadID, 16>;
extern SquadPool _squad_pool;

using SoldierPool = Pool<Soldier, SoldierID, 64>;
extern SoldierPool _soldier_pool;

/**
 * A single soldier, or a vehicle (which is the only member of its squad, see rts_vehicle.h).
 * Soldiers always belong to a squad; orders are given to the squad.
 *
 * Everything above the "drawing cache" line is part of the simulation: it is saved,
 * included in the network sync check, and changed only from the game loop or commands.
 */
struct Soldier : SoldierPool::PoolItem<&_soldier_pool> {
	SquadID squad = SquadID::Invalid(); ///< The squad this soldier belongs to.
	uint8_t slot = 0; ///< Place in the squad formation.
	Direction direction = Direction::S; ///< Where the soldier looks.
	int32_t x = 0; ///< X position in RTS units.
	int32_t y = 0; ///< Y position in RTS units.
	uint16_t hp = RTS_SOLDIER_HP; ///< Hit points; the soldier dies at 0.
	uint8_t burst_left = 0; ///< Shots left in the current burst.
	uint16_t cooldown = 0; ///< Ticks until the soldier may shoot again.
	SoldierID target = SoldierID::Invalid(); ///< The enemy soldier this soldier shoots at.
	bool moving = false; ///< Did the soldier move in this tick? Set before it shoots, so it is never read stale.
	bool has_post = false; ///< Does the soldier have a post of his own (see Squad::ChoosePosts())? Only used while the squad stands.
	int32_t post_x = 0; ///< X of the post in RTS units.
	int32_t post_y = 0; ///< Y of the post in RTS units.
	Direction turret = Direction::S; ///< Vehicle: where the turret points.
	uint8_t turn_wait = 0; ///< Vehicle: ticks until the hull can turn again.
	uint8_t turret_wait = 0; ///< Vehicle: ticks until the turret can turn again.
	uint8_t second_burst = 0; ///< Vehicle: shots left in the current burst of the second weapon.
	uint16_t second_cooldown = 0; ///< Vehicle: ticks until the second weapon may shoot again.
	uint16_t deploy = 0; ///< Gun: how far it is deployed, in ticks, see RtsVehicleInfo::deploy_ticks.
	VehicleID seat = VehicleID::Invalid(); ///< The part of a train or road vehicle where he has a seat. Counted in Vehicle::rts_troops.
	bool seated = false; ///< Does he sit there already? Otherwise he is still running to it.
	VehicleID car = VehicleID::Invalid(); ///< Armoured train: the part of the train this is, see rts_train.h.

	/* Copies of the state of the squad, for speed: not saved, restored after loading. */
	RtsUnitType type = RtsUnitType::Infantry; ///< Same as Squad::type, except for the cars of an armoured train, where it is saved.
	bool aboard = false; ///< Is he inside a carrier (see Squad::carrier), a train or a road vehicle (see #seated)?
	bool in_bunker = false; ///< Is he inside a pillbox (see Squad::bunker)? He can shoot and be hit there, but is not drawn.

	/* Drawing cache: not saved, not part of the simulation. */
	int32_t z = 0; ///< Height of the ground below the soldier, in whole world pixels (for sorting against other sprites).
	Point screen{}; ///< Exact position of the feet in viewport coordinates, finer than a world pixel.
	uint8_t anim = 0; ///< Walk animation counter.
	uint8_t fire_anim = 0; ///< Ticks left to show the shooting pose.
	Direction aim_dir = Direction::S; ///< Direction of the last shot, for the shooting pose.
	bool digging = false; ///< Did the soldier dig in this tick? For the digging pose.
	Rect coord{INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN}; ///< Bounding box on screen (viewport coordinates), for redrawing and clicks.

	Soldier(SoldierID index) : SoldierPool::PoolItem<&_soldier_pool>(index) {}
	Soldier(SoldierID index, SquadID squad, uint8_t slot, int32_t x, int32_t y) :
		SoldierPool::PoolItem<&_soldier_pool>(index), squad(squad), slot(slot), x(x), y(y) {}
	~Soldier();

	/** @return X position in world pixels. */
	inline int WorldX() const { return this->x / RTS_SUBPIXELS; }
	/** @return Y position in world pixels. */
	inline int WorldY() const { return this->y / RTS_SUBPIXELS; }
	/** @return Is the soldier alive? Soldiers killed in this tick are removed at its end. */
	inline bool IsAlive() const { return this->hp > 0; }
	/** @return Can the soldier be seen and hit (alive and not inside a carrier)? */
	inline bool IsOnMap() const { return this->IsAlive() && !this->aboard; }
	/** @return Is it a vehicle? */
	inline bool IsVehicle() const { return this->type != RtsUnitType::Infantry; }
	TileIndex GetTile() const;

	void Step(int32_t tx, int32_t ty, int speed);
	void UpdateDrawCache();
	void MarkDirty() const;
};

/** A squad: a group of soldiers that is selected and ordered as one, or a single vehicle. */
struct Squad : SquadPool::PoolItem<&_squad_pool> {
	CompanyID owner = CompanyID::Invalid(); ///< The company that owns the squad, or #RTS_HOSTILE_OWNER.
	RtsWeapon weapon = RtsWeapon::Rifle; ///< The weapon of all soldiers of the squad.
	SquadState state = SquadState::Idle; ///< What the squad is doing.
	Direction facing = Direction::S; ///< Direction of the formation.
	int32_t x = 0; ///< X of the formation centre in RTS units.
	int32_t y = 0; ///< Y of the formation centre in RTS units.
	TileIndex dest = INVALID_TILE; ///< Tile the squad was ordered to.
	std::vector<TileIndex> path{}; ///< Tiles to walk through in straight lines (centre to centre), the last one is the destination.
	uint16_t path_pos = 0; ///< Index in #path of the tile the squad walks to now.
	int32_t seg_x = 0; ///< X where the current straight piece of the walk started, in RTS units.
	int32_t seg_y = 0; ///< Y where the current straight piece of the walk started, in RTS units.
	int32_t seg_done = 0; ///< Distance already walked on the current straight piece, in RTS units.
	std::vector<SoldierID> soldiers{}; ///< The soldiers, in formation order.
	SquadID target = SquadID::Invalid(); ///< The enemy squad the squad was ordered to attack.
	SquadID enemy = SquadID::Invalid(); ///< The enemy squad it fights now: the target, or the nearest enemy in range.
	CivilianID fire_civ = CivilianID::Invalid(); ///< The civilian the squad was ordered to shoot at (Shift + right click).
	TileIndex fire_tile = INVALID_TILE; ///< Northern tile of the house the squad was ordered to shoot at (Shift + right click).
	bool need_posts = false; ///< The soldiers need new posts (see ChoosePosts()) as soon as possible.
	std::vector<TileIndex> dig_tiles{}; ///< Tiles of the trench the squad was ordered to dig; empty when it does not dig.
	Direction dig_facing = Direction::NE; ///< Where the squad looked when it was ordered to dig; the trench runs across it.
	RtsUnitType type = RtsUnitType::Infantry; ///< Infantry, or a kind of vehicle.
	SquadID carrier = SquadID::Invalid(); ///< The carrier the squad is in; such a squad is not on the map.
	SquadID board = SquadID::Invalid(); ///< The carrier the squad was ordered to get into.
	uint8_t board_wait = 0; ///< Ticks the squad has been waiting next to that carrier for all its soldiers.

	uint8_t full_size = 0; ///< Number of soldiers the squad was hired with; a depot refills it up to this.
	TownID town = TownID::Invalid(); ///< The town a militia squad defends.
	RtsBuildingID bunker = RtsBuildingID::Invalid(); ///< The pillbox the squad is in.
	RtsBuildingID enter = RtsBuildingID::Invalid(); ///< The pillbox the squad was ordered to get into.
	RtsBuildingID work = RtsBuildingID::Invalid(); ///< Engineers: the building they were ordered to build or repair.

	TileIndex way = INVALID_TILE; ///< Engineers: the road, track or bridge they were ordered to blow up or repair, see RtsWay::tile.
	bool way_repair = false; ///< Engineers: do they repair it?
	uint16_t way_work = 0; ///< Engineers: ticks of work on the charge.

	RtsRideState ride_state = RtsRideState::None; ///< Riding on a train or road vehicle, see rts_ride.h.
	bool seek_ride = false; ///< When the next path is planned, look whether riding is faster.
	bool ride_leave = false; ///< Get out at the next stop, whatever it is: there is a new order.
	uint8_t rides = 0; ///< Number of rides planned for the current order, so nobody rides around forever.
	TileIndex ride_goal = INVALID_TILE; ///< Where the squad was ordered to; #dest is the station while it goes there.
	StationID ride_from = StationID::Invalid(); ///< The station where the squad gets in.
	StationID ride_to = StationID::Invalid(); ///< The station where it gets out.
	VehicleType ride_type = VehicleType::Invalid; ///< Train or road vehicle.
	VehicleID ride_vehicle = VehicleID::Invalid(); ///< The front of the vehicle, from RtsRideState::Boarding on.
	uint16_t ride_wait = 0; ///< Ticks spent waiting, getting in, or inside a vehicle that does not move.
	uint16_t ride_limit = 0; ///< The squad walks after waiting this long at the station.

	/* An armoured train, see rts_train.h. Its #path starts where its front is, and ends where it arrives or reverses. */
	std::vector<uint8_t> path_dirs{}; ///< Track direction on every tile of #path.
	bool last_leg = false; ///< Does it arrive at the end of #path? Otherwise it reverses there.
	uint8_t train_legs = 0; ///< Number of paths planned for the current order, so it does not drive back and forth forever.
	uint16_t stalled = 0; ///< Ticks it could not drive on.

	Squad(SquadID index) : SquadPool::PoolItem<&_squad_pool>(index) {}
	Squad(SquadID index, CompanyID owner, RtsWeapon weapon, int32_t x, int32_t y) :
		SquadPool::PoolItem<&_squad_pool>(index), owner(owner), weapon(weapon), x(x), y(y), seg_x(x), seg_y(y) {}
	~Squad();

	/** @return Is it a vehicle? */
	inline bool IsVehicle() const { return this->type != RtsUnitType::Infantry; }
	/** @return Is the squad inside a carrier? */
	inline bool IsAboard() const { return this->carrier != SquadID::Invalid(); }
	/** @return Is the squad inside a train or road vehicle? */
	inline bool IsRiding() const { return this->ride_state == RtsRideState::Riding; }
	/** @return Is the squad inside something that moves, so it is not on the map? */
	inline bool IsInside() const { return this->IsAboard() || this->IsRiding(); }
	/** @return Where the player ordered the squad to, or INVALID_TILE. */
	inline TileIndex GetOrderTile() const { return this->ride_goal != INVALID_TILE ? this->ride_goal : this->dest; }
	/** @return Is the squad inside a pillbox? */
	inline bool IsInBunker() const { return this->bunker != RtsBuildingID::Invalid(); }
	/** @return Are these engineers, who can build? */
	inline bool IsEngineers() const { return this->type == RtsUnitType::Infantry && this->weapon == RtsWeapon::Engineer; }
	TileIndex GetTile() const;
	Point GetFormationSpot(uint slot) const;
	Point GetWalkableFormationSpot(uint slot) const;
	Point GetSoldierSpot(const Soldier *s) const;
	bool IsInFiringLine() const;
	void GetThreatPoint(int32_t &tx, int32_t &ty) const;
	bool GetArtilleryAim(int32_t &x, int32_t &y) const;
	void Tick();
	void Stop();
	void ClearOrders();
	void GoTo(TileIndex tile);
	void RideAlong();
	void ClearPosts();
	void LeaveBunker();
	void MarkDirty() const;

private:
	void PlanPath();
	void Advance(int remaining);
	void VehicleTick();
	void ArtilleryThink();
	void TrainTick();
	void PlanTrain();
	void DriveTrain(Train *t);
	void TrainFollowTarget();
	void GetAboard();
	void FollowBoardOrder();
	void UpdateFacing();
	void UpdateEnemy();
	void FollowTarget();
	void ChoosePosts();
	void DigTick();
	void BunkerTick();
	void FollowEnterOrder();
	bool FollowWorkOrder();
	bool FollowWayOrder(Point &place);
	void WayWork();
	void LightFuse(const Point &place);
	Point GetDigSpot(uint slot) const;
};

/**
 * Are the owners of two squads enemies? For now every company fights every other one,
 * and the test enemies (#RTS_HOSTILE_OWNER) fight everybody.
 * @param a Owner of the first squad.
 * @param b Owner of the second squad.
 * @return \c true if they shoot at each other.
 */
inline bool RtsAreEnemies(Owner a, Owner b)
{
	return a != b;
}

int64_t RtsDistanceSquared(int32_t x1, int32_t y1, int32_t x2, int32_t y2);
uint64_t RtsIntSqrt(uint64_t num);
Direction RtsVectorToDirection(int64_t dx, int64_t dy);
Direction RtsTurnTowards(Direction cur, int64_t dx, int64_t dy);
Point RtsDirectionVector(Direction dir);
bool RtsIsStraightWalkable(int32_t x1, int32_t y1, int32_t x2, int32_t y2);
TileIndex RtsTileAt(int32_t x, int32_t y);
int32_t RtsGroundHeight(int32_t x, int32_t y);
Point RtsToScreen(int32_t x, int32_t y, int32_t height);

Squad *RtsCreateSquad(Owner owner, TileIndex tile, RtsWeapon weapon, uint8_t soldiers);
Squad *RtsCreateVehicle(Owner owner, TileIndex tile, RtsUnitType type);
Soldier *RtsAddSoldier(Squad *sq, int32_t x, int32_t y);

void RtsGameTick();
uint32_t RtsSyncChecksum();
void RtsAfterLoad();
void RtsChangeOwnership(CompanyID old_owner, CompanyID new_owner);

#endif /* RTS_UNIT_H */
