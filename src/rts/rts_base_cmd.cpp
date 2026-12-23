/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */


/** @file rts_base_cmd.cpp Commands of the military buildings and towns: building, hiring, choosing the first town. */

#include "../stdafx.h"
#include "../bridge_map.h"
#include "../command_func.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../landscape.h"
#include "../landscape_cmd.h"
#include "../map_func.h"
#include "../object_base.h"
#include "../openttd.h"
#include "../slope_func.h"
#include "../tile_cmd.h"
#include "../town.h"
#include "../water_map.h"
#include "../window_func.h"
#include "rts_building.h"
#include "rts_cmd.h"
#include "rts_gui.h"
#include "rts_pathfind.h"
#include "rts_town.h"
#include "rts_unit.h"
#include "rts_vehicle.h"
#include "rts_ways.h"

#include "table/strings.h"

#include "../safeguards.h"

extern CommandCost CheckBuildableTile(TileIndex tile, DiagDirections invalid_dirs, int &allowed_z, bool allow_steep, bool check_bridge);

/** Squads that a new company gets in its first town. */
static constexpr struct {
	RtsHire hire; ///< The unit.
	int8_t x; ///< Offset from the centre of the town along X, in tiles.
	int8_t y; ///< Offset from the centre of the town along Y, in tiles.
} RTS_FIRST_UNITS[] = {
	{ RtsHire::Engineers, 1, 1 },
	{ RtsHire::Rifles, -1, 1 },
};

/**
 * Check that a squad exists and obeys the current company, and that it is on the map.
 * @param squad_id The squad.
 * @param[out] sq The squad.
 * @return An error if not.
 */
static CommandCost RtsCheckSquad(SquadID squad_id, Squad *&sq)
{
	sq = Squad::GetIfValid(squad_id);
	if (sq == nullptr || sq->IsAboard()) return CMD_ERROR;
	return RtsCheckSquadOwnership(sq);
}

/**
 * The town of the current company that a building on an area can belong to.
 * @param area The tiles of the building.
 * @return The nearest own town in reach, or TownID::Invalid().
 */
static TownID RtsFindTownForBuilding(const TileArea &area)
{
	TownID best = TownID::Invalid();
	uint best_dist = UINT_MAX;
	for (const auto &[town, t] : _rts_towns) {
		if (t.owner != _current_company || !Town::IsValidID(town)) continue;
		const uint dist = DistanceMax(area.GetCentreTile(), Town::Get(town)->xy);
		if (dist > RtsGetBuildRadius(town) || dist >= best_dist) continue;
		best = town;
		best_dist = dist;
	}
	return best;
}

/**
 * Order engineers to build a military building. The construction site appears at once, and the engineers go there.
 * @param flags Type of operation.
 * @param tile Northern tile of the building.
 * @param type Kind of building.
 * @param squad_id The engineers.
 * @return The cost of this operation or an error.
 */
CommandCost CmdRtsBuild(DoCommandFlags flags, TileIndex tile, RtsBuildingType type, SquadID squad_id)
{
	if (_game_mode != GameMode::Normal || !Company::IsValidID(_current_company)) return CMD_ERROR;
	if (type >= RtsBuildingType::End) return CMD_ERROR;
	Squad *sq;
	CommandCost ret = RtsCheckSquad(squad_id, sq);
	if (ret.Failed()) return ret;
	if (!sq->IsEngineers()) return CommandCost(STR_ERROR_RTS_NOT_ENGINEERS);
	if (!RtsBuilding::CanAllocateItem() || !Object::CanAllocateItem()) return CommandCost(STR_ERROR_TOO_MANY_OBJECTS);
	if (Town::GetNumItems() == 0) return CommandCost(STR_ERROR_MUST_FOUND_TOWN_FIRST);

	const RtsBuildingInfo &bi = RtsGetBuildingInfo(type);
	if (TileX(tile) + bi.size > Map::MaxX() || TileY(tile) + bi.size > Map::MaxY()) return CommandCost(STR_ERROR_TOO_CLOSE_TO_EDGE_OF_MAP);
	const TileArea area(tile, bi.size, bi.size);

	TownID town = TownID::Invalid();
	if (bi.near_town) {
		town = RtsFindTownForBuilding(area);
		if (town == TownID::Invalid()) return CommandCost(STR_ERROR_RTS_NOT_NEAR_OWN_TOWN);
	}
	for (const Squad *o : Squad::Iterate()) {
		if (!o->IsInside() && RtsAreEnemies(_current_company, o->owner) && DistanceMax(o->GetTile(), tile) < RTS_BUILD_ENEMY_DISTANCE) return CommandCost(STR_ERROR_RTS_ENEMY_TOO_CLOSE);
	}

	/* The land: like for other objects, houses and roads are never removed. */
	CommandCost cost(ExpensesType::Construction, bi.cost);
	const DoCommandFlags clear_flags = DoCommandFlags{flags}.Set({DoCommandFlag::Auto, DoCommandFlag::NoWater});
	auto [slope, allowed_z] = GetTileSlopeZ(tile);
	if (slope != SLOPE_FLAT) allowed_z++;
	for (TileIndex t : area) {
		if (!IsValidTile(t)) return CommandCost(STR_ERROR_TOO_CLOSE_TO_EDGE_OF_MAP);
		if (HasTileWaterGround(t)) return CommandCost(STR_ERROR_CAN_T_BUILD_ON_WATER);
		cost.AddCost(Command<Commands::LandscapeClear>::Do(DoCommandFlags{clear_flags}.Reset(DoCommandFlag::Execute), t));
		cost.AddCost(CheckBuildableTile(t, {}, allowed_z, false, false));
		if (IsBridgeAbove(t)) return CommandCost(STR_ERROR_MUST_DEMOLISH_BRIDGE_FIRST);
	}
	if (cost.Failed()) return cost;

	if (flags.Test(DoCommandFlag::Execute)) {
		for (TileIndex t : area) Command<Commands::LandscapeClear>::Do(clear_flags, t);
		const RtsBuilding *b = RtsPlaceBuilding(type, tile, _current_company, town);

		RtsOnSquadOrderChanged(sq);
		sq->LeaveBunker();
		sq->ClearOrders();
		sq->work = b->index;
		sq->GoTo(tile);
	}
	return cost;
}

/**
 * Order engineers to go on building a military building, or to repair it.
 * @param flags Type of operation.
 * @param squad_id The engineers.
 * @param building_id The building.
 * @return The cost of this operation or an error.
 */
CommandCost CmdRtsWork(DoCommandFlags flags, SquadID squad_id, RtsBuildingID building_id)
{
	Squad *sq;
	CommandCost ret = RtsCheckSquad(squad_id, sq);
	if (ret.Failed()) return ret;
	if (!sq->IsEngineers()) return CommandCost(STR_ERROR_RTS_NOT_ENGINEERS);
	const RtsBuilding *b = RtsBuilding::GetIfValid(building_id);
	if (b == nullptr) return CMD_ERROR;
	if (b->GetOwner() != sq->owner) return CheckTileOwnership(b->tile);
	if (!b->NeedsWork()) return CommandCost(STR_ERROR_RTS_NOTHING_TO_REPAIR);

	if (flags.Test(DoCommandFlag::Execute)) {
		RtsOnSquadOrderChanged(sq);
		sq->LeaveBunker();
		sq->ClearOrders();
		sq->work = b->index;
		sq->GoTo(b->tile);
	}
	return CommandCost();
}

/**
 * Give engineers an order for a road, track or bridge.
 * @param sq The engineers.
 * @param way The way.
 * @param repair Shall they repair it, or blow it up?
 */
static void RtsOrderWay(Squad *sq, TileIndex way, bool repair)
{
	RtsOnSquadOrderChanged(sq);
	sq->LeaveBunker();
	sq->ClearOrders();
	sq->way = way;
	sq->way_repair = repair;
	/* The end of a bridge that is closer. */
	TileIndex goal = way;
	if (RtsIsBridgeWay(way)) {
		const TileIndex end = GetOtherBridgeEnd(way);
		if (DistanceSquare(end, sq->GetTile()) < DistanceSquare(way, sq->GetTile())) goal = end;
	}
	sq->GoTo(goal);
}

/**
 * Order engineers to blow up a road, track or bridge, whoever owns it. They walk there, place a charge and run.
 * @param flags Type of operation.
 * @param squad_id The squad.
 * @param tile Any tile of it.
 * @return The cost of this operation or an error.
 */
CommandCost CmdRtsDemolish(DoCommandFlags flags, SquadID squad_id, TileIndex tile)
{
	Squad *sq;
	CommandCost ret = RtsCheckSquad(squad_id, sq);
	if (ret.Failed()) return ret;
	if (!sq->IsEngineers()) return CommandCost(STR_ERROR_RTS_NOT_ENGINEERS);
	const TileIndex way = RtsGetWayTile(tile);
	if (way == INVALID_TILE) return CommandCost(STR_ERROR_RTS_NO_WAY_HERE);
	if (RtsIsWayBroken(way)) return CommandCost(STR_ERROR_RTS_BROKEN_ALREADY);

	if (flags.Test(DoCommandFlag::Execute)) RtsOrderWay(sq, way, false);
	return CommandCost();
}

/**
 * Order engineers to repair a road, track or bridge, whoever owns it.
 * @param flags Type of operation.
 * @param squad_id The squad.
 * @param tile Any tile of it.
 * @return The cost of this operation or an error.
 */
CommandCost CmdRtsRepairWay(DoCommandFlags flags, SquadID squad_id, TileIndex tile)
{
	Squad *sq;
	CommandCost ret = RtsCheckSquad(squad_id, sq);
	if (ret.Failed()) return ret;
	if (!sq->IsEngineers()) return CommandCost(STR_ERROR_RTS_NOT_ENGINEERS);
	const TileIndex way = RtsGetWayTile(tile);
	if (way == INVALID_TILE || !RtsIsWayBroken(way)) return CommandCost(STR_ERROR_RTS_NOTHING_TO_REPAIR);

	if (flags.Test(DoCommandFlag::Execute)) RtsOrderWay(sq, way, true);
	return CommandCost();
}

/**
 * Order a squad to get into a pillbox.
 * @param flags Type of operation.
 * @param squad_id The squad.
 * @param building_id The pillbox.
 * @return The cost of this operation or an error.
 */
CommandCost CmdRtsEnter(DoCommandFlags flags, SquadID squad_id, RtsBuildingID building_id)
{
	Squad *sq;
	CommandCost ret = RtsCheckSquad(squad_id, sq);
	if (ret.Failed()) return ret;
	const RtsBuilding *b = RtsBuilding::GetIfValid(building_id);
	if (b == nullptr) return CMD_ERROR;
	if (b->GetOwner() != sq->owner) return CheckTileOwnership(b->tile);
	if (b->type != RtsBuildingType::Pillbox || sq->IsVehicle()) return CommandCost(STR_ERROR_RTS_NO_ROOM);
	if (!b->IsFinished()) return CommandCost(STR_ERROR_RTS_NOT_FINISHED);
	if (sq->bunker == b->index) return CommandCost();
	if (!RtsIsBunkerFree(b, sq)) return CommandCost(STR_ERROR_RTS_CARRIER_FULL);

	if (flags.Test(DoCommandFlag::Execute)) {
		RtsOnSquadOrderChanged(sq);
		sq->LeaveBunker();
		sq->ClearOrders();
		sq->enter = b->index;
		sq->GoTo(b->tile);
	}
	return CommandCost();
}

/**
 * Find a place of the current company that hires units: a building, or the centre of a town.
 * @param building_id The building, or RtsBuildingID::Invalid() for a town.
 * @param town_id The town.
 * @param[out] options The units for hire there.
 * @return The place, or \c nullptr.
 */
static RtsProduction *RtsFindOwnPlace(RtsBuildingID building_id, TownID town_id, std::span<const RtsHire> &options)
{
	if (!Company::IsValidID(_current_company)) return nullptr;
	if (building_id != RtsBuildingID::Invalid()) {
		RtsBuilding *b = RtsBuilding::GetIfValid(building_id);
		if (b == nullptr || b->GetOwner() != _current_company) return nullptr;
		options = RtsGetHireOptions(b->type);
		return b;
	}
	auto it = _rts_towns.find(town_id);
	if (it == _rts_towns.end() || it->second.owner != _current_company) return nullptr;
	options = RtsGetTownHireOptions();
	return &it->second;
}

/**
 * Redraw the window of a place that hires units.
 * @param building_id The building, or RtsBuildingID::Invalid() for a town.
 * @param town_id The town.
 */
static void RtsPlaceChanged(RtsBuildingID building_id, TownID town_id)
{
	if (building_id != RtsBuildingID::Invalid()) {
		SetWindowDirty(WindowClass::RtsBuilding, building_id);
	} else {
		SetWindowDirty(WindowClass::RtsTown, town_id);
	}
}

/**
 * Hire a unit: it is paid now, and appears when it is trained and all units before it are ready.
 * Cargo in the stock of the building makes it cheaper and faster.
 * @param flags Type of operation.
 * @param building_id The building, or RtsBuildingID::Invalid() for a town.
 * @param town_id The town.
 * @param hire The unit.
 * @return The cost of this operation or an error.
 */
CommandCost CmdRtsHire(DoCommandFlags flags, RtsBuildingID building_id, TownID town_id, RtsHire hire)
{
	std::span<const RtsHire> options;
	RtsProduction *p = RtsFindOwnPlace(building_id, town_id, options);
	if (p == nullptr || std::ranges::find(options, hire) == options.end()) return CMD_ERROR;
	const RtsBuilding *b = RtsBuilding::GetIfValid(building_id);
	if (b != nullptr && !b->IsFinished()) return CommandCost(STR_ERROR_RTS_NOT_FINISHED);
	if (p->queue.size() >= RtsProduction::MAX_QUEUE) return CommandCost(STR_ERROR_RTS_QUEUE_FULL);

	const RtsOrder order = p->MakeOrder(hire);
	if (flags.Test(DoCommandFlag::Execute)) {
		p->AddOrder(order);
		RtsPlaceChanged(building_id, town_id);
	}
	return CommandCost(ExpensesType::NewVehicles, order.GetCost());
}

/**
 * Cancel a unit that is waiting or being trained. The money and the cargo come back.
 * @param flags Type of operation.
 * @param building_id The building, or RtsBuildingID::Invalid() for a town.
 * @param town_id The town.
 * @param position Position in the queue.
 * @return The cost of this operation or an error.
 */
CommandCost CmdRtsCancelHire(DoCommandFlags flags, RtsBuildingID building_id, TownID town_id, uint8_t position)
{
	std::span<const RtsHire> options;
	RtsProduction *p = RtsFindOwnPlace(building_id, town_id, options);
	if (p == nullptr || position >= p->queue.size()) return CMD_ERROR;

	const Money cost = p->queue[position].GetCost();
	if (flags.Test(DoCommandFlag::Execute)) {
		p->CancelOrder(position);
		RtsPlaceChanged(building_id, town_id);
	}
	return CommandCost(ExpensesType::NewVehicles, -cost);
}

/**
 * Choose where new units go when they are ready.
 * @param flags Type of operation.
 * @param building_id The building, or RtsBuildingID::Invalid() for a town.
 * @param town_id The town.
 * @param tile The tile, or INVALID_TILE to let them wait at the door.
 * @return The cost of this operation or an error.
 */
CommandCost CmdRtsSetRally(DoCommandFlags flags, RtsBuildingID building_id, TownID town_id, TileIndex tile)
{
	std::span<const RtsHire> options;
	RtsProduction *p = RtsFindOwnPlace(building_id, town_id, options);
	if (p == nullptr || options.empty()) return CMD_ERROR;
	if (tile != INVALID_TILE && !IsValidTile(tile)) return CMD_ERROR;

	if (flags.Test(DoCommandFlag::Execute)) {
		RtsMarkRallyDirty(p->rally);
		p->rally = tile;
		RtsMarkRallyDirty(p->rally);
		RtsPlaceChanged(building_id, town_id);
	}
	return CommandCost();
}

/**
 * A company without towns chooses its first one. The militia goes home, and the company gets its first squads.
 * @param flags Type of operation.
 * @param town_id The town.
 * @return The cost of this operation or an error.
 */
CommandCost CmdRtsClaimTown(DoCommandFlags flags, TownID town_id)
{
	if (_game_mode != GameMode::Normal || !Company::IsValidID(_current_company)) return CMD_ERROR;
	auto it = _rts_towns.find(town_id);
	const Town *town = Town::GetIfValid(town_id);
	if (it == _rts_towns.end() || town == nullptr) return CMD_ERROR;
	if (RtsHasTown(_current_company)) return CommandCost(STR_ERROR_RTS_HAS_TOWN);
	if (!it->second.IsFree()) return CommandCost(STR_ERROR_RTS_TOWN_TAKEN);
	if (town->cache.population > RtsGetFirstTownLimit()) return CommandCost(STR_ERROR_RTS_TOWN_TOO_BIG);

	uint soldiers = 0;
	for (const auto &unit : RTS_FIRST_UNITS) soldiers += RtsGetHireInfo(unit.hire).soldiers;
	if (!Squad::CanAllocateItem(std::size(RTS_FIRST_UNITS)) || !Soldier::CanAllocateItem(soldiers)) return CommandCost(STR_ERROR_RTS_TOO_MANY_UNITS);

	if (flags.Test(DoCommandFlag::Execute)) {
		RtsSetTownOwner(it->second, _current_company);
		for (const auto &unit : RTS_FIRST_UNITS) {
			const TileIndex place = TileAddWrap(town->xy, unit.x, unit.y);
			const TileIndex tile = RtsNearestWalkableTile(place == INVALID_TILE ? town->xy : place, 8);
			if (tile == INVALID_TILE) continue;
			const RtsHireInfo &hi = RtsGetHireInfo(unit.hire);
			RtsCreateSquad(_current_company, tile, hi.weapon, hi.soldiers);
		}
	}
	return CommandCost();
}
