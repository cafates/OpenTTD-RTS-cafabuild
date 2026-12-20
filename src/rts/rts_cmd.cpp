/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rts_cmd.cpp Commands of the RTS units. */

#include "../stdafx.h"
#include "../command_func.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../map_func.h"
#include "../openttd.h"
#include "rts_cmd.h"
#include "rts_unit.h"
#include "rts_pathfind.h"
#include "rts_gui.h"

#include "table/strings.h"

#include "../safeguards.h"

/**
 * Spawn a squad of soldiers for the current company. A test cheat until barracks exist.
 * @param flags Type of operation.
 * @param tile Tile to spawn the squad on.
 * @param soldiers Number of soldiers in the squad.
 * @return The cost of this operation or an error.
 */
CommandCost CmdRtsSpawnSquad(DoCommandFlags flags, TileIndex tile, uint8_t soldiers)
{
	if (_game_mode != GameMode::Normal) return CMD_ERROR;
	if (!Company::IsValidID(_current_company)) return CMD_ERROR;
	if (soldiers == 0 || soldiers > RTS_MAX_SQUAD_SIZE) return CMD_ERROR;
	if (!RtsIsTileWalkable(tile)) return CommandCost(STR_ERROR_RTS_CAN_T_WALK_HERE);
	if (!Squad::CanAllocateItem() || !Soldier::CanAllocateItem(soldiers)) return CommandCost(STR_ERROR_RTS_TOO_MANY_UNITS);

	if (flags.Test(DoCommandFlag::Execute)) {
		int32_t cx = TileX(tile) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2;
		int32_t cy = TileY(tile) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2;
		Squad *sq = Squad::Create(_current_company, cx, cy);

		/* Reserve the slots first: the formation depends on the size of the squad. */
		sq->soldiers.resize(soldiers, SoldierID::Invalid());
		for (uint8_t slot = 0; slot < soldiers; slot++) {
			Point spot = sq->GetFormationSpot(slot);
			if (!RtsIsTileWalkable(TileVirtXY(spot.x / RTS_SUBPIXELS, spot.y / RTS_SUBPIXELS))) spot = { cx, cy };
			Soldier *s = Soldier::Create(sq->index, slot, spot.x, spot.y);
			s->direction = sq->facing;
			sq->soldiers[slot] = s->index;
			s->UpdateDrawCache();
		}
	}

	return CommandCost();
}

/**
 * Order a squad to walk to a tile.
 * @param flags Type of operation.
 * @param squad_id The squad.
 * @param dest Destination tile.
 * @return The cost of this operation or an error.
 */
CommandCost CmdRtsMoveSquad(DoCommandFlags flags, SquadID squad_id, TileIndex dest)
{
	Squad *sq = Squad::GetIfValid(squad_id);
	if (sq == nullptr) return CMD_ERROR;

	CommandCost ret = CheckOwnership(sq->owner);
	if (ret.Failed()) return ret;

	if (dest >= Map::Size() || !IsValidTile(dest)) return CMD_ERROR;

	if (flags.Test(DoCommandFlag::Execute)) {
		RtsOnSquadOrderChanged(sq); // Old destination flag.
		sq->dest = dest;
		sq->path.clear();
		sq->path_pos = 0;
		sq->state = SquadState::NeedPath;
		RtsOnSquadOrderChanged(sq); // New destination flag.
	}

	return CommandCost();
}

/**
 * Remove a squad and its soldiers.
 * @param flags Type of operation.
 * @param squad_id The squad.
 * @return The cost of this operation or an error.
 */
CommandCost CmdRtsRemoveSquad(DoCommandFlags flags, SquadID squad_id)
{
	Squad *sq = Squad::GetIfValid(squad_id);
	if (sq == nullptr) return CMD_ERROR;

	CommandCost ret = CheckOwnership(sq->owner);
	if (ret.Failed()) return ret;

	if (flags.Test(DoCommandFlag::Execute)) {
		RtsOnSquadOrderChanged(sq);
		delete sq;
	}

	return CommandCost();
}
