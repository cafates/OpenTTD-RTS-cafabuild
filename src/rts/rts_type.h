/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rts_type.h Basic types of the RTS units (squads and soldiers). */

#ifndef RTS_TYPE_H
#define RTS_TYPE_H

#include "../core/pool_type.hpp"
#include "../tile_type.h"

/** The type of the IDs of squads. */
using SquadID = PoolID<uint16_t, struct SquadIDTag, 64000, 0xFFFF>;

/** The type of the IDs of soldiers. */
using SoldierID = PoolID<uint32_t, struct SoldierIDTag, 0xFF000, 0xFFFFF>;

struct Squad;
struct Soldier;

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

/** What a squad is doing right now. */
enum class SquadState : uint8_t {
	Idle = 0, ///< Standing still.
	NeedPath = 1, ///< Got a move order, waiting for the pathfinder.
	Moving = 2, ///< Walking along its path.
};

#endif /* RTS_TYPE_H */
