/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_cmd.h Commands of the RTS units.
 *
 * Every change to squads and soldiers that a player asks for goes through these
 * commands, so it is sent to the server and executed on all clients in the same tick.
 * Orders are never "estimated": Shift + right click is an order of its own (shoot on purpose),
 * not the cost preview that Shift means for building tools.
 */

#ifndef RTS_CMD_H
#define RTS_CMD_H

#include "../command_type.h"
#include "../town_type.h"
#include "rts_type.h"

/**
 * An order to the selected squads is one command per squad, all at once. The usual limits of the server are made for
 * building tools: it would take many frames to give the order to everybody, and the server would even disconnect a
 * player with more than 16 squads. The settings only count when they are higher; players have the old values in their openttd.cfg.
 */
static constexpr int RTS_MIN_COMMANDS_PER_FRAME = 16;
static constexpr size_t RTS_MIN_COMMANDS_IN_QUEUE = 2048; ///< See #RTS_MIN_COMMANDS_PER_FRAME.

CommandCost CmdRtsSpawnSquad(DoCommandFlags flags, TileIndex tile, uint8_t soldiers, RtsWeapon weapon, bool hostile);
CommandCost CmdRtsMoveSquad(DoCommandFlags flags, SquadID squad_id, TileIndex dest, bool walk_only);
CommandCost CmdRtsRemoveSquad(DoCommandFlags flags, SquadID squad_id);
CommandCost CmdRtsAttackSquad(DoCommandFlags flags, SquadID squad_id, SquadID target_id);
CommandCost CmdRtsDigTrench(DoCommandFlags flags, SquadID squad_id);
CommandCost CmdRtsFireAt(DoCommandFlags flags, SquadID squad_id, CivilianID civ_id, TileIndex tile);
CommandCost CmdRtsSpawnVehicle(DoCommandFlags flags, TileIndex tile, RtsUnitType type, bool hostile);
CommandCost CmdRtsBoard(DoCommandFlags flags, SquadID squad_id, SquadID carrier_id);
CommandCost CmdRtsUnload(DoCommandFlags flags, SquadID carrier_id);
CommandCost CmdRtsBuild(DoCommandFlags flags, TileIndex tile, RtsBuildingType type, SquadID squad_id);
CommandCost CmdRtsWork(DoCommandFlags flags, SquadID squad_id, RtsBuildingID building_id);
CommandCost CmdRtsEnter(DoCommandFlags flags, SquadID squad_id, RtsBuildingID building_id);
CommandCost CmdRtsHire(DoCommandFlags flags, RtsBuildingID building_id, TownID town_id, RtsHire hire);
CommandCost CmdRtsCancelHire(DoCommandFlags flags, RtsBuildingID building_id, TownID town_id, uint8_t position);
CommandCost CmdRtsSetRally(DoCommandFlags flags, RtsBuildingID building_id, TownID town_id, TileIndex tile);
CommandCost CmdRtsClaimTown(DoCommandFlags flags, TownID town_id);
CommandCost CmdRtsDemolish(DoCommandFlags flags, SquadID squad_id, TileIndex tile);
CommandCost CmdRtsRepairWay(DoCommandFlags flags, SquadID squad_id, TileIndex tile);
CommandCost CmdRtsBuyTrain(DoCommandFlags flags, TileIndex depot, uint32_t cars);

DEF_CMD_TRAIT(Commands::RtsSpawnSquad, CmdRtsSpawnSquad, {}, CommandType::VehicleConstruction)
DEF_CMD_TRAIT(Commands::RtsMoveSquad, CmdRtsMoveSquad, CommandFlag::NoEst, CommandType::VehicleManagement)
DEF_CMD_TRAIT(Commands::RtsRemoveSquad, CmdRtsRemoveSquad, {}, CommandType::VehicleConstruction)
DEF_CMD_TRAIT(Commands::RtsAttackSquad, CmdRtsAttackSquad, CommandFlag::NoEst, CommandType::VehicleManagement)
DEF_CMD_TRAIT(Commands::RtsDigTrench, CmdRtsDigTrench, {}, CommandType::VehicleManagement)
DEF_CMD_TRAIT(Commands::RtsFireAt, CmdRtsFireAt, CommandFlag::NoEst, CommandType::VehicleManagement)
DEF_CMD_TRAIT(Commands::RtsSpawnVehicle, CmdRtsSpawnVehicle, {}, CommandType::VehicleConstruction)
DEF_CMD_TRAIT(Commands::RtsBoard, CmdRtsBoard, CommandFlag::NoEst, CommandType::VehicleManagement)
DEF_CMD_TRAIT(Commands::RtsUnload, CmdRtsUnload, CommandFlag::NoEst, CommandType::VehicleManagement)
DEF_CMD_TRAIT(Commands::RtsBuild, CmdRtsBuild, CommandFlag::Auto, CommandType::LandscapeConstruction)
DEF_CMD_TRAIT(Commands::RtsWork, CmdRtsWork, CommandFlag::NoEst, CommandType::VehicleManagement)
DEF_CMD_TRAIT(Commands::RtsEnter, CmdRtsEnter, CommandFlag::NoEst, CommandType::VehicleManagement)
DEF_CMD_TRAIT(Commands::RtsHire, CmdRtsHire, CommandFlag::NoEst, CommandType::VehicleConstruction)
DEF_CMD_TRAIT(Commands::RtsCancelHire, CmdRtsCancelHire, CommandFlag::NoEst, CommandType::VehicleConstruction)
DEF_CMD_TRAIT(Commands::RtsSetRally, CmdRtsSetRally, CommandFlag::NoEst, CommandType::RouteManagement)
DEF_CMD_TRAIT(Commands::RtsClaimTown, CmdRtsClaimTown, CommandFlag::NoEst, CommandType::OtherManagement)
DEF_CMD_TRAIT(Commands::RtsDemolish, CmdRtsDemolish, CommandFlag::NoEst, CommandType::VehicleManagement)
DEF_CMD_TRAIT(Commands::RtsRepairWay, CmdRtsRepairWay, CommandFlag::NoEst, CommandType::VehicleManagement)
DEF_CMD_TRAIT(Commands::RtsBuyTrain, CmdRtsBuyTrain, {}, CommandType::VehicleConstruction)

CommandCost RtsCheckSquadOwnership(const Squad *sq);

#endif /* RTS_CMD_H */
