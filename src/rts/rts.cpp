/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rts.cpp Common entry points of the OpenTTD RTS fork: console commands. */

#include "../stdafx.h"
#include "../command_func.h"
#include "../company_func.h"
#include "../console_func.h"
#include "../console_internal.h"
#include "../map_func.h"
#include "../openttd.h"
#include "../rev.h"
#include "../core/string_consumer.hpp"
#include "../network/core/network_game_info.h"
#include "../timer/timer_game_tick.h"
#include "rts.h"
#include "rts_cmd.h"
#include "rts_gui.h"
#include "rts_pathfind.h"
#include "rts_unit.h"

#include "table/strings.h"

#include "../safeguards.h"

/**
 * Print which OpenTTD RTS build is running, so players can check that they all have the same one.
 * @copydoc IConsoleCmdProc
 */
static bool ConRtsVersion(std::span<std::string_view> argv)
{
	if (argv.empty()) {
		IConsolePrint(CC_HELP, "Show the OpenTTD RTS build. All players in a network game need the same build. Usage: 'rts_version'.");
		return true;
	}

	IConsolePrint(CC_DEFAULT, "{}, based on OpenTTD {}", RTS_GAME_NAME, RTS_UPSTREAM_BASE);
	IConsolePrint(CC_DEFAULT, "Revision:         {}", _openttd_revision);
	IConsolePrint(CC_DEFAULT, "Network revision: {}", GetNetworkRevisionString());
	return true;
}

/**
 * Parse a tile given as "<x> <y>" in the console.
 * @param x_arg X argument.
 * @param y_arg Y argument.
 * @return The tile, or INVALID_TILE (an error was printed).
 */
static TileIndex ParseConsoleTile(std::string_view x_arg, std::string_view y_arg)
{
	auto x = ParseInteger<uint32_t>(x_arg, 0);
	auto y = ParseInteger<uint32_t>(y_arg, 0);
	if (!x.has_value() || !y.has_value() || *x >= Map::SizeX() || *y >= Map::SizeY()) {
		IConsolePrint(CC_ERROR, "Tile does not exist.");
		return INVALID_TILE;
	}
	return TileXY(*x, *y);
}

/**
 * Spawn a squad for the local company (test cheat).
 * @copydoc IConsoleCmdProc
 */
static bool ConRtsSpawn(std::span<std::string_view> argv)
{
	if (argv.empty()) {
		IConsolePrint(CC_HELP, "Spawn a squad of soldiers for your company (test cheat). Usage: 'rts_spawn [<soldiers>] [<tile x> <tile y>]'.");
		IConsolePrint(CC_HELP, "Without a tile the squad appears in the middle of the screen. Default size: {}, maximum: {}.", RTS_DEFAULT_SQUAD_SIZE, RTS_MAX_SQUAD_SIZE);
		return true;
	}
	if (argv.size() != 1 && argv.size() != 2 && argv.size() != 4) return false;
	if (_game_mode != GameMode::Normal) {
		IConsolePrint(CC_ERROR, "Only possible in a running game.");
		return true;
	}

	uint8_t soldiers = RTS_DEFAULT_SQUAD_SIZE;
	if (argv.size() >= 2) {
		auto n = ParseInteger<uint32_t>(argv[1], 0);
		if (!n.has_value() || *n == 0 || *n > RTS_MAX_SQUAD_SIZE) {
			IConsolePrint(CC_ERROR, "The number of soldiers must be between 1 and {}.", RTS_MAX_SQUAD_SIZE);
			return true;
		}
		soldiers = static_cast<uint8_t>(*n);
	}

	TileIndex tile = (argv.size() == 4) ? ParseConsoleTile(argv[2], argv[3]) : RtsGetMainViewportCentreTile();
	if (tile == INVALID_TILE) {
		if (argv.size() != 4) IConsolePrint(CC_ERROR, "No place to spawn: give a tile, e.g. 'rts_spawn 6 64 64'.");
		return true;
	}
	/* Do not fail just because the tile is a house or water: use the nearest free tile. */
	TileIndex free_tile = RtsNearestWalkableTile(tile, 8);
	if (free_tile != INVALID_TILE) tile = free_tile;

	Command<Commands::RtsSpawnSquad>::Post(STR_ERROR_RTS_CAN_T_SPAWN_SQUAD, tile, soldiers);
	return true;
}

/**
 * Order a squad to walk somewhere (mainly for automated tests).
 * @copydoc IConsoleCmdProc
 */
static bool ConRtsMove(std::span<std::string_view> argv)
{
	if (argv.empty()) {
		IConsolePrint(CC_HELP, "Send one of your squads to a tile. Usage: 'rts_move <squad> <tile x> <tile y>'. See 'rts_info' for squad numbers.");
		return true;
	}
	if (argv.size() != 4) return false;

	auto id = ParseInteger<uint32_t>(argv[1], 0);
	if (!id.has_value() || !Squad::IsValidID(*id)) {
		IConsolePrint(CC_ERROR, "Squad does not exist.");
		return true;
	}
	TileIndex tile = ParseConsoleTile(argv[2], argv[3]);
	if (tile == INVALID_TILE) return true;

	Command<Commands::RtsMoveSquad>::Post(STR_ERROR_RTS_CAN_T_MOVE_SQUAD, SquadID(*id), tile);
	return true;
}

/**
 * Remove all squads of the local company.
 * @copydoc IConsoleCmdProc
 */
static bool ConRtsClear(std::span<std::string_view> argv)
{
	if (argv.empty()) {
		IConsolePrint(CC_HELP, "Remove all squads of your company. Usage: 'rts_clear'.");
		return true;
	}

	std::vector<SquadID> ids;
	for (const Squad *sq : Squad::Iterate()) {
		if (sq->owner == _local_company) ids.push_back(sq->index);
	}
	for (SquadID id : ids) {
		Command<Commands::RtsRemoveSquad>::Post(STR_ERROR_RTS_CAN_T_REMOVE_SQUAD, id);
	}
	IConsolePrint(CC_DEFAULT, "Removing {} squad(s).", ids.size());
	return true;
}

/**
 * Show the squads and the sync checksum of the units.
 * @copydoc IConsoleCmdProc
 */
static bool ConRtsInfo(std::span<std::string_view> argv)
{
	if (argv.empty()) {
		IConsolePrint(CC_HELP, "List the squads and show the checksum of all units (must be equal for all players). Usage: 'rts_info'.");
		return true;
	}

	static const char * const state_names[] = { "idle", "planning", "moving" };
	for (const Squad *sq : Squad::Iterate()) {
		TileIndex tile = sq->GetTile();
		IConsolePrint(CC_DEFAULT, "Squad {}: company {}, {} soldiers, at {}x{}, {}{}", sq->index, sq->owner + 1, sq->soldiers.size(),
			TileX(tile), TileY(tile), state_names[to_underlying(sq->state)],
			sq->dest == INVALID_TILE ? std::string{} : fmt::format(" to {}x{}", TileX(sq->dest), TileY(sq->dest)));
	}
	IConsolePrint(CC_DEFAULT, "{} squad(s), {} soldier(s), tick {}, checksum {:08x}", Squad::GetNumItems(), Soldier::GetNumItems(),
		TimerGameTick::counter, RtsSyncChecksum());
	return true;
}

/** Register the console commands of the RTS fork. Called once from IConsoleStdLibRegister(). */
void RtsRegisterConsoleCommands()
{
	IConsole::CmdRegister("rts_version", ConRtsVersion);
	IConsole::CmdRegister("rts_spawn", ConRtsSpawn);
	IConsole::CmdRegister("rts_move", ConRtsMove);
	IConsole::CmdRegister("rts_clear", ConRtsClear);
	IConsole::CmdRegister("rts_info", ConRtsInfo);
}
