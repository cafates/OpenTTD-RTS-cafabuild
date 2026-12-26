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
#include "../direction_func.h"
#include "../map_func.h"
#include "../openttd.h"
#include "../town.h"
#include "../town_map.h"
#include "rts_building.h"
#include "rts_civilian.h"
#include "rts_cmd.h"
#include "rts_combat.h"
#include "rts_cover.h"
#include "rts_unit.h"
#include "rts_vehicle.h"
#include "rts_ways.h"
#include "rts_pathfind.h"
#include "rts_gui.h"

#include "table/strings.h"

#include "../safeguards.h"

/**
 * Can the current company give orders to this squad?
 * Its own squads, and the test enemies (only from the console, the mouse cannot select them).
 * @param sq The squad.
 * @return An error if not.
 */
CommandCost RtsCheckSquadOwnership(const Squad *sq)
{
	if (sq->owner == RTS_HOSTILE_OWNER) return CommandCost();
	if (sq->owner == RTS_MILITIA_OWNER) return CMD_ERROR;
	return CheckOwnership(sq->owner);
}

/**
 * Is a squad in a pillbox from which it can shoot at a point? Then it stays inside when it is ordered to.
 * @param sq The squad.
 * @param x X of the point in RTS units.
 * @param y Y of the point in RTS units.
 * @return \c true if it can.
 */
static bool RtsCanShootFromBunker(const Squad *sq, int32_t x, int32_t y)
{
	if (!sq->IsInBunker()) return false;
	const int64_t range = RtsGetWeaponInfo(sq->weapon).range;
	return RtsDistanceSquared(sq->x, sq->y, x, y) <= range * range && RtsHasLineOfFire(sq->x, sq->y, x, y);
}

/**
 * Spawn a squad of soldiers for the current company, or a test enemy squad. A test cheat until barracks exist.
 * @param flags Type of operation.
 * @param tile Tile to spawn the squad on.
 * @param soldiers Number of soldiers in the squad.
 * @param weapon Weapon of the squad.
 * @param hostile Spawn a test enemy squad, hostile to everybody, instead of an own squad.
 * @return The cost of this operation or an error.
 */
CommandCost CmdRtsSpawnSquad(DoCommandFlags flags, TileIndex tile, uint8_t soldiers, RtsWeapon weapon, bool hostile)
{
	if (_game_mode != GameMode::Normal) return CMD_ERROR;
	if (!Company::IsValidID(_current_company)) return CMD_ERROR;
	if (soldiers == 0 || soldiers > RTS_MAX_SQUAD_SIZE) return CMD_ERROR;
	if (weapon >= RtsWeapon::InfantryEnd) return CMD_ERROR;
	if (!RtsIsTileWalkable(tile)) return CommandCost(STR_ERROR_RTS_CAN_T_WALK_HERE);
	if (!Squad::CanAllocateItem() || !Soldier::CanAllocateItem(soldiers)) return CommandCost(STR_ERROR_RTS_TOO_MANY_UNITS);

	if (flags.Test(DoCommandFlag::Execute)) {
		RtsCreateSquad(hostile ? RTS_HOSTILE_OWNER : _current_company, tile, weapon, soldiers);
	}

	return CommandCost();
}

/**
 * Order a squad to go to a tile. Infantry takes a train or road vehicle of the company when that is clearly faster.
 * @param flags Type of operation.
 * @param squad_id The squad.
 * @param dest Destination tile.
 * @param walk_only Do not ride, whatever is faster.
 * @return The cost of this operation or an error.
 */
CommandCost CmdRtsMoveSquad(DoCommandFlags flags, SquadID squad_id, TileIndex dest, bool walk_only)
{
	Squad *sq = Squad::GetIfValid(squad_id);
	if (sq == nullptr) return CMD_ERROR;

	CommandCost ret = RtsCheckSquadOwnership(sq);
	if (ret.Failed()) return ret;
	if (sq->IsAboard()) return CMD_ERROR; // Only the carrier can be ordered.

	if (dest >= Map::Size() || !IsValidTile(dest)) return CMD_ERROR;

	if (flags.Test(DoCommandFlag::Execute)) {
		RtsOnSquadOrderChanged(sq); // Old destination flag.
		sq->LeaveBunker();
		sq->ClearOrders(); // A move order ends an attack, digging and so on.
		sq->dest = dest;
		sq->path.clear();
		sq->path_pos = 0;
		sq->state = SquadState::NeedPath;
		sq->seek_ride = !walk_only && !sq->IsVehicle();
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

	CommandCost ret = RtsCheckSquadOwnership(sq);
	if (ret.Failed()) return ret;

	if (flags.Test(DoCommandFlag::Execute)) {
		RtsOnSquadOrderChanged(sq);
		delete sq;
	}

	return CommandCost();
}

/**
 * Order a squad to attack an enemy squad: it walks towards it until it can shoot, and follows it.
 * @param flags Type of operation.
 * @param squad_id The squad.
 * @param target_id The enemy squad.
 * @return The cost of this operation or an error.
 */
CommandCost CmdRtsAttackSquad(DoCommandFlags flags, SquadID squad_id, SquadID target_id)
{
	Squad *sq = Squad::GetIfValid(squad_id);
	if (sq == nullptr) return CMD_ERROR;

	CommandCost ret = RtsCheckSquadOwnership(sq);
	if (ret.Failed()) return ret;
	if (sq->IsAboard()) return CMD_ERROR; // Only the carrier can be ordered.

	const Squad *target = Squad::GetIfValid(target_id);
	if (target == nullptr) return CMD_ERROR;
	if (target->IsAboard()) return CMD_ERROR;
	if (!RtsAreEnemies(sq->owner, target->owner)) return CommandCost(STR_ERROR_RTS_NOT_AN_ENEMY);
	if (!RtsCanHurtUnit(sq, target->type)) return CommandCost(STR_ERROR_RTS_ARMOUR_TOO_THICK);

	if (flags.Test(DoCommandFlag::Execute)) {
		RtsOnSquadOrderChanged(sq); // Old destination flag and attack marker.
		const bool stay = RtsCanShootFromBunker(sq, target->x, target->y);
		if (!stay) sq->LeaveBunker();
		sq->ClearOrders();
		sq->target = target->index;
		sq->enemy = target->index;
		if (stay) {
			RtsOnSquadOrderChanged(sq);
			return CommandCost();
		}
		/* Walk towards the target; the squad stops by itself once it can shoot. */
		sq->dest = target->GetTile();
		sq->path.clear();
		sq->path_pos = 0;
		sq->state = SquadState::NeedPath;
		RtsOnSquadOrderChanged(sq);
	}

	return CommandCost();
}

/**
 * Order a squad to dig a trench where it stands: on the tile of its centre, and for bigger squads also on the
 * tiles beside it, across the direction the squad looks. A walking squad stops first.
 * @param flags Type of operation.
 * @param squad_id The squad.
 * @return The cost of this operation or an error.
 */
CommandCost CmdRtsDigTrench(DoCommandFlags flags, SquadID squad_id)
{
	Squad *sq = Squad::GetIfValid(squad_id);
	if (sq == nullptr) return CMD_ERROR;

	CommandCost ret = RtsCheckSquadOwnership(sq);
	if (ret.Failed()) return ret;
	if (sq->IsAboard()) return CMD_ERROR; // Only the carrier can be ordered.

	if (sq->IsVehicle()) return CommandCost(STR_ERROR_RTS_VEHICLES_CAN_T_DIG);

	if (sq->IsInBunker() || sq->IsRiding()) return CommandCost(STR_ERROR_RTS_CAN_T_DIG_HERE);
	const TileIndex centre = sq->GetTile();
	if (!RtsCanDigTrench(centre)) {
		return CommandCost(RtsIsTrench(centre) ? STR_ERROR_RTS_ALREADY_TRENCH : STR_ERROR_RTS_CAN_T_DIG_HERE);
	}

	/* One tile per RTS_TRENCH_SPOTS soldiers: the centre, then alternately right and left of it. */
	const uint wanted = (static_cast<uint>(sq->soldiers.size()) + RTS_TRENCH_SPOTS - 1) / RTS_TRENCH_SPOTS;
	const TileIndexDiffC side = TileIndexDiffCByDir(ChangeDir(sq->facing, DirDiff::Right90));
	std::vector<TileIndex> tiles = { centre };
	for (int i = 1; tiles.size() < wanted && i <= 4; i++) {
		const int dist = (i + 1) / 2 * (i % 2 == 1 ? 1 : -1);
		const int tx = static_cast<int>(TileX(centre)) + side.x * dist;
		const int ty = static_cast<int>(TileY(centre)) + side.y * dist;
		if (tx < 0 || ty < 0 || tx > static_cast<int>(Map::MaxX()) || ty > static_cast<int>(Map::MaxY())) continue;
		const TileIndex tile = TileXY(tx, ty);
		if (RtsCanDigTrench(tile)) tiles.push_back(tile);
	}

	if (flags.Test(DoCommandFlag::Execute)) {
		RtsOnSquadOrderChanged(sq); // Old destination flag and attack marker.
		sq->ClearOrders();
		if (sq->state != SquadState::Idle) sq->Stop();
		sq->ClearPosts();
		sq->dig_tiles = std::move(tiles);
		sq->dig_facing = sq->facing;
		RtsOnSquadOrderChanged(sq);
	}

	return CommandCost();
}

/**
 * Order a squad to shoot at a civilian or a house on purpose, or at a road, track or bridge if it has explosive weapons.
 * The squad walks until it can shoot.
 * Killing civilians this way makes the town dislike the company much more than an accident.
 * @param flags Type of operation.
 * @param squad_id The squad.
 * @param civ_id The civilian to shoot at, or CivilianID::Invalid() to shoot at a house.
 * @param tile Any tile of the house, road, track or bridge to shoot at (when no civilian is given).
 * @return The cost of this operation or an error.
 */
CommandCost CmdRtsFireAt(DoCommandFlags flags, SquadID squad_id, CivilianID civ_id, TileIndex tile)
{
	Squad *sq = Squad::GetIfValid(squad_id);
	if (sq == nullptr) return CMD_ERROR;

	CommandCost ret = RtsCheckSquadOwnership(sq);
	if (ret.Failed()) return ret;
	if (sq->IsAboard()) return CMD_ERROR; // Only the carrier can be ordered.

	TileIndex house = INVALID_TILE;
	if (civ_id != CivilianID::Invalid() && RtsGetWeaponInfo(sq->weapon).IsArtillery()) {
		return CommandCost(STR_ERROR_RTS_NOT_WITH_ARTILLERY);
	} else if (civ_id != CivilianID::Invalid()) {
		const Civilian *c = Civilian::GetIfValid(civ_id);
		if (c == nullptr || !c->IsVisible()) return CommandCost(STR_ERROR_RTS_NOTHING_TO_SHOOT_AT);
	} else if (const RtsBuilding *b = RtsGetBuildingAt(tile); b != nullptr) {
		if (!RtsAreEnemies(sq->owner, b->GetOwner())) return CommandCost(STR_ERROR_RTS_NOT_AN_ENEMY);
		if (!RtsCanHurtBuilding(sq, b)) return CommandCost(STR_ERROR_RTS_ARMOUR_TOO_THICK);
		house = b->tile;
	} else if (const TileIndex way = RtsGetWayTile(tile); way != INVALID_TILE) {
		if (!RtsGetWeaponInfo(sq->weapon).IsExplosive()) return CommandCost(STR_ERROR_RTS_NEEDS_EXPLOSIVES);
		if (RtsIsWayBroken(way)) return CommandCost(STR_ERROR_RTS_BROKEN_ALREADY);
		house = way;
	} else {
		if (tile >= Map::Size() || !IsValidTile(tile) || !IsTileType(tile, TileType::House)) return CommandCost(STR_ERROR_RTS_NOTHING_TO_SHOOT_AT);
		HouseID type = GetHouseType(tile);
		house = tile + GetHouseNorthPart(type);
	}

	if (flags.Test(DoCommandFlag::Execute)) {
		RtsOnSquadOrderChanged(sq); // Old destination flag and attack marker.
		const Civilian *c = Civilian::GetIfValid(civ_id);
		const int32_t tx = c != nullptr ? c->x : TileX(house) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2; // Of a bridge: one end.
		const int32_t ty = c != nullptr ? c->y : TileY(house) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2;
		if (!RtsCanShootFromBunker(sq, tx, ty)) sq->LeaveBunker();
		sq->ClearOrders();
		sq->fire_civ = civ_id;
		sq->fire_tile = house;
		/* Stay where we are; the squad walks closer by itself when it cannot shoot from here. */
		if (sq->state != SquadState::Idle) sq->Stop();
		RtsOnSquadOrderChanged(sq);
	}

	return CommandCost();
}

/**
 * Spawn a military vehicle on a tile. For now a cheat to test vehicles; later they are built in workshops.
 * @param flags Type of operation.
 * @param tile Where the vehicle appears.
 * @param type Kind of vehicle.
 * @param hostile Spawn a test enemy that fights everybody, instead of a vehicle of the company.
 * @return The cost of this operation or an error.
 */
CommandCost CmdRtsSpawnVehicle(DoCommandFlags flags, TileIndex tile, RtsUnitType type, bool hostile)
{
	if (_game_mode != GameMode::Normal) return CMD_ERROR;
	if (!Company::IsValidID(_current_company)) return CMD_ERROR;
	if (type == RtsUnitType::Infantry || type >= RtsUnitType::Train) return CMD_ERROR; // Trains need a depot, see CmdRtsBuyTrain().
	if (!RtsIsTileWalkable(tile)) return CommandCost(STR_ERROR_RTS_CAN_T_WALK_HERE);
	if (!Squad::CanAllocateItem() || !Soldier::CanAllocateItem()) return CommandCost(STR_ERROR_RTS_TOO_MANY_UNITS);

	if (flags.Test(DoCommandFlag::Execute)) {
		RtsCreateVehicle(hostile ? RTS_HOSTILE_OWNER : _current_company, tile, type);
	}

	return CommandCost();
}

/**
 * Order a squad to get into an armoured personnel carrier. The carrier stops and waits for it.
 * @param flags Type of operation.
 * @param squad_id The squad.
 * @param carrier_id The carrier.
 * @return The cost of this operation or an error.
 */
CommandCost CmdRtsBoard(DoCommandFlags flags, SquadID squad_id, SquadID carrier_id)
{
	Squad *sq = Squad::GetIfValid(squad_id);
	Squad *carrier = Squad::GetIfValid(carrier_id);
	if (sq == nullptr || carrier == nullptr) return CMD_ERROR;

	CommandCost ret = RtsCheckSquadOwnership(sq);
	if (ret.Failed()) return ret;
	if (sq->IsAboard() || carrier->owner != sq->owner) return CMD_ERROR;
	if (sq->IsVehicle() || sq->soldiers.size() > RtsGetCarrierCapacity(carrier)) return CommandCost(STR_ERROR_RTS_NO_ROOM);
	if (!RtsIsCarrierFree(carrier, sq)) return CommandCost(STR_ERROR_RTS_CARRIER_FULL);

	if (flags.Test(DoCommandFlag::Execute)) {
		if (carrier->state != SquadState::Idle) carrier->Stop();
		RtsOnSquadOrderChanged(sq);
		sq->LeaveBunker();
		sq->ClearOrders();
		sq->board = carrier->index;
		sq->GoTo(RtsGetCarrierPart(carrier, sq)->GetTile());
	}

	return CommandCost();
}

/**
 * Order an armoured personnel carrier to let its squad out, or a squad to get out of its pillbox,
 * or out of its train or road vehicle at the next stop.
 * @param flags Type of operation.
 * @param carrier_id The carrier, or the squad in a pillbox, train or road vehicle.
 * @return The cost of this operation or an error.
 */
CommandCost CmdRtsUnload(DoCommandFlags flags, SquadID carrier_id)
{
	Squad *carrier = Squad::GetIfValid(carrier_id);
	if (carrier == nullptr) return CMD_ERROR;

	CommandCost ret = RtsCheckSquadOwnership(carrier);
	if (ret.Failed()) return ret;
	if (carrier->IsRiding()) {
		if (flags.Test(DoCommandFlag::Execute)) {
			RtsOnSquadOrderChanged(carrier);
			carrier->ClearOrders();
			RtsOnSquadOrderChanged(carrier);
		}
		return CommandCost();
	}
	if (carrier->IsInBunker()) {
		if (flags.Test(DoCommandFlag::Execute)) {
			RtsOnSquadOrderChanged(carrier);
			carrier->ClearOrders();
			carrier->LeaveBunker();
		}
		return CommandCost();
	}
	if (RtsGetPassengers(carrier) == nullptr) return CommandCost(STR_ERROR_RTS_CARRIER_EMPTY);

	if (flags.Test(DoCommandFlag::Execute)) RtsLetPassengersOut(carrier);

	return CommandCost();
}
