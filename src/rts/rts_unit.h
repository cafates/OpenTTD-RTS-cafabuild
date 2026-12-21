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
#include "../core/geometry_type.hpp"

using SquadPool = Pool<Squad, SquadID, 16>;
extern SquadPool _squad_pool;

using SoldierPool = Pool<Soldier, SoldierID, 64>;
extern SoldierPool _soldier_pool;

/**
 * A single soldier. Soldiers always belong to a squad; orders are given to the squad.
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

	/* Drawing cache: not saved, not part of the simulation. */
	int32_t z = 0; ///< Height of the ground below the soldier, in whole world pixels (for sorting against other sprites).
	Point screen{}; ///< Exact position of the feet in viewport coordinates, finer than a world pixel.
	uint8_t anim = 0; ///< Walk animation counter.
	bool moving = false; ///< Did the soldier move in the last tick?
	Rect coord{INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN}; ///< Bounding box on screen (viewport coordinates), for redrawing and clicks.

	Soldier(SoldierID index) : SoldierPool::PoolItem<&_soldier_pool>(index) {}
	Soldier(SoldierID index, SquadID squad, uint8_t slot, int32_t x, int32_t y) :
		SoldierPool::PoolItem<&_soldier_pool>(index), squad(squad), slot(slot), x(x), y(y) {}
	~Soldier();

	/** @return X position in world pixels. */
	inline int WorldX() const { return this->x / RTS_SUBPIXELS; }
	/** @return Y position in world pixels. */
	inline int WorldY() const { return this->y / RTS_SUBPIXELS; }
	TileIndex GetTile() const;

	void Step(int32_t tx, int32_t ty, int speed);
	void UpdateDrawCache();
	void MarkDirty() const;
};

/** A squad: a group of soldiers that is selected and ordered as one. */
struct Squad : SquadPool::PoolItem<&_squad_pool> {
	CompanyID owner = CompanyID::Invalid(); ///< The company that owns the squad.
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

	Squad(SquadID index) : SquadPool::PoolItem<&_squad_pool>(index) {}
	Squad(SquadID index, CompanyID owner, int32_t x, int32_t y) :
		SquadPool::PoolItem<&_squad_pool>(index), owner(owner), x(x), y(y), seg_x(x), seg_y(y) {}
	~Squad();

	TileIndex GetTile() const;
	Point GetFormationSpot(uint slot) const;
	Point GetWalkableFormationSpot(uint slot) const;
	void Tick();
	void MarkDirty() const;

private:
	void PlanPath();
	void Advance();
	void UpdateFacing();
};

void RtsGameTick();
uint32_t RtsSyncChecksum();
void RtsAfterLoad();
void RtsChangeOwnership(CompanyID old_owner, CompanyID new_owner);

#endif /* RTS_UNIT_H */
