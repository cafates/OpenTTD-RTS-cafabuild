/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rts_civilian.h Civilians: town people who walk the streets, panic in fights and can be killed. */

#ifndef RTS_CIVILIAN_H
#define RTS_CIVILIAN_H

#include "rts_type.h"
#include "../company_type.h"
#include "../direction_type.h"
#include "../town_type.h"
#include "../gfx_type.h"
#include "../core/geometry_type.hpp"

using CivilianPool = Pool<Civilian, CivilianID, 64>;
extern CivilianPool _civilian_pool;

/** Number of different looks of civilians (body shape and colour of the clothes). */
static constexpr uint8_t RTS_CIVILIAN_LOOKS = 16;

/**
 * A civilian of a town. Civilians come out of the houses of their town, stroll along the
 * streets and go into a house again. When there is shooting nearby they run away and hide
 * in a house until it is quiet again. Bullets kill them; the town then dislikes the shooter.
 *
 * Everything above the "drawing cache" line is part of the simulation: it is saved,
 * included in the network sync check, and changed only from the game loop or commands.
 */
struct Civilian : CivilianPool::PoolItem<&_civilian_pool> {
	TownID town = TownID::Invalid(); ///< The town the civilian lives in.
	CivilianState state = CivilianState::Walking; ///< What the civilian is doing.
	uint8_t look = 0; ///< Appearance: bit 0 is the body (man or woman), bits 1-3 the colour of the clothes.
	Direction direction = Direction::S; ///< Where the civilian looks.
	uint8_t hp = RTS_CIVILIAN_HP; ///< Hit points; the civilian dies at 0.
	int8_t lane = 0; ///< Sideways offset from the middle of the street, in world pixels, so people do not all walk on one line.
	int32_t x = 0; ///< X position in RTS units.
	int32_t y = 0; ///< Y position in RTS units.
	int32_t tx = 0; ///< X of the point the civilian walks to, in RTS units.
	int32_t ty = 0; ///< Y of the point the civilian walks to, in RTS units.
	TileIndex from = INVALID_TILE; ///< The tile the civilian came from, so a stroll does not turn back; the street in front of the house when hiding.
	TileIndex house = INVALID_TILE; ///< The house the civilian walks into or hides in.
	uint16_t timer = 0; ///< Walking: ticks before going home; fleeing: ticks of panic left; hiding: ticks before coming out.
	int32_t danger_x = 0; ///< X of the last gunfire the civilian heard, in RTS units.
	int32_t danger_y = 0; ///< Y of the last gunfire the civilian heard, in RTS units.

	/* Drawing cache: not saved, not part of the simulation. */
	int32_t z = 0; ///< Height of the ground below the civilian, in whole world pixels.
	Point screen{}; ///< Exact position of the feet in viewport coordinates.
	uint8_t anim = 0; ///< Walk animation counter.
	bool moving = false; ///< Did the civilian move in the last tick?
	Rect coord{INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN}; ///< Bounding box on screen (viewport coordinates), for redrawing and clicks.

	Civilian(CivilianID index) : CivilianPool::PoolItem<&_civilian_pool>(index) {}
	~Civilian();

	/** @return Is the civilian alive? Civilians killed in this tick are removed in the next one. */
	inline bool IsAlive() const { return this->hp > 0; }
	/** @return Can the civilian be seen and hit (alive and not inside a house)? */
	inline bool IsVisible() const { return this->IsAlive() && this->state != CivilianState::Hiding; }
	/** @return Is the civilian a woman? */
	inline bool IsWoman() const { return (this->look & 1) != 0; }
	/** @return X position in world pixels. */
	inline int WorldX() const { return this->x / RTS_SUBPIXELS; }
	/** @return Y position in world pixels. */
	inline int WorldY() const { return this->y / RTS_SUBPIXELS; }
	TileIndex GetTile() const;

	bool Tick();
	void Panic(int32_t from_x, int32_t from_y);
	void WalkTo(TileIndex tile);
	void UpdateDrawCache();
	void MarkDirty() const;

private:
	int GetSpeed() const;
	bool OnArrived();
	void ChooseNextTile();
	bool TryEnterHouse();
	void TickHiding();
	void ComeOut();
};

void RtsCivilianTick();
void RtsCiviliansHearShot(int32_t shooter_x, int32_t shooter_y, int32_t impact_x, int32_t impact_y);
void RtsHitCivilian(Civilian *c, uint damage, Owner shooter, bool deliberate, int32_t from_x, int32_t from_y);
void RtsCiviliansHouseCollapsed(std::span<const TileIndex> tiles, Owner shooter, bool deliberate);
uint32_t RtsCivilianChecksum(uint32_t hash);
void RtsCivilianAfterLoad();
PaletteID RtsGetCivilianPalette(uint8_t look);
uint RtsGetCivilianBody(uint8_t look);

#endif /* RTS_CIVILIAN_H */
