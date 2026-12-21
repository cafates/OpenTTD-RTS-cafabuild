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
#include "rts_combat.h"
#include "rts_cover.h"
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
 * Spawn a squad: shared code of rts_spawn and rts_enemy.
 * Arguments: [<weapon>] [<soldiers>] [<tile x> <tile y>].
 * @param argv The arguments of the console command.
 * @param hostile Spawn a test enemy squad.
 * @return \c false if the arguments are wrong.
 */
static bool RtsConsoleSpawn(std::span<std::string_view> argv, bool hostile)
{
	if (argv.size() > 5) return false;
	if (_game_mode != GameMode::Normal) {
		IConsolePrint(CC_ERROR, "Only possible in a running game.");
		return true;
	}

	size_t arg = 1;
	RtsWeapon weapon = RtsWeapon::Rifle;
	if (arg < argv.size() && !ParseInteger<uint32_t>(argv[arg], 0).has_value()) {
		auto w = RtsParseWeapon(argv[arg]);
		if (!w.has_value()) {
			IConsolePrint(CC_ERROR, "Unknown weapon '{}'. Weapons: rifle, smg, mg.", argv[arg]);
			return true;
		}
		weapon = *w;
		arg++;
	}

	uint8_t soldiers = RTS_DEFAULT_SQUAD_SIZE;
	if (argv.size() - arg == 1 || argv.size() - arg == 3) {
		auto n = ParseInteger<uint32_t>(argv[arg], 0);
		if (!n.has_value() || *n == 0 || *n > RTS_MAX_SQUAD_SIZE) {
			IConsolePrint(CC_ERROR, "The number of soldiers must be between 1 and {}.", RTS_MAX_SQUAD_SIZE);
			return true;
		}
		soldiers = static_cast<uint8_t>(*n);
		arg++;
	}
	if (argv.size() - arg != 0 && argv.size() - arg != 2) return false;

	bool explicit_tile = argv.size() - arg == 2;
	TileIndex tile = explicit_tile ? ParseConsoleTile(argv[arg], argv[arg + 1]) : RtsGetMainViewportCentreTile();
	if (tile == INVALID_TILE) {
		if (!explicit_tile) IConsolePrint(CC_ERROR, "No place to spawn: give a tile, e.g. 'rts_spawn 6 64 64'.");
		return true;
	}
	/* Do not fail just because the tile is a house or water: use the nearest free tile. */
	TileIndex free_tile = RtsNearestWalkableTile(tile, 8);
	if (free_tile != INVALID_TILE) tile = free_tile;

	Command<Commands::RtsSpawnSquad>::Post(STR_ERROR_RTS_CAN_T_SPAWN_SQUAD, tile, soldiers, weapon, hostile);
	return true;
}

/**
 * Spawn a squad for the local company (test cheat).
 * @copydoc IConsoleCmdProc
 */
static bool ConRtsSpawn(std::span<std::string_view> argv)
{
	if (argv.empty()) {
		IConsolePrint(CC_HELP, "Spawn a squad of soldiers for your company (test cheat). Usage: 'rts_spawn [<weapon>] [<soldiers>] [<tile x> <tile y>]'.");
		IConsolePrint(CC_HELP, "Weapons: rifle (default), smg, mg. Without a tile the squad appears in the middle of the screen. Default size: {}, maximum: {}.", RTS_DEFAULT_SQUAD_SIZE, RTS_MAX_SQUAD_SIZE);
		return true;
	}
	return RtsConsoleSpawn(argv, false);
}

/**
 * Spawn a test enemy squad, hostile to everybody.
 * @copydoc IConsoleCmdProc
 */
static bool ConRtsEnemy(std::span<std::string_view> argv)
{
	if (argv.empty()) {
		IConsolePrint(CC_HELP, "Spawn a grey enemy squad that fights everybody (test cheat). Usage: 'rts_enemy [<weapon>] [<soldiers>] [<tile x> <tile y>]'.");
		IConsolePrint(CC_HELP, "Weapons: rifle (default), smg, mg. Without a tile it appears in the middle of the screen. It holds its position; 'rts_move' can move it.");
		return true;
	}
	return RtsConsoleSpawn(argv, true);
}

/**
 * Order a squad to walk somewhere (mainly for automated tests).
 * @copydoc IConsoleCmdProc
 */
static bool ConRtsMove(std::span<std::string_view> argv)
{
	if (argv.empty()) {
		IConsolePrint(CC_HELP, "Send one of your squads (or an enemy test squad) to a tile. Usage: 'rts_move <squad> <tile x> <tile y>'. See 'rts_info' for squad numbers.");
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
 * Order a squad to attack another one (mainly for automated tests).
 * @copydoc IConsoleCmdProc
 */
static bool ConRtsAttack(std::span<std::string_view> argv)
{
	if (argv.empty()) {
		IConsolePrint(CC_HELP, "Order one of your squads (or an enemy test squad) to attack a squad. Usage: 'rts_attack <squad> <target squad>'. See 'rts_info' for squad numbers.");
		return true;
	}
	if (argv.size() != 3) return false;

	auto id = ParseInteger<uint32_t>(argv[1], 0);
	auto target = ParseInteger<uint32_t>(argv[2], 0);
	if (!id.has_value() || !Squad::IsValidID(*id) || !target.has_value() || !Squad::IsValidID(*target)) {
		IConsolePrint(CC_ERROR, "Squad does not exist.");
		return true;
	}

	Command<Commands::RtsAttackSquad>::Post(STR_ERROR_RTS_CAN_T_ATTACK, SquadID(*id), SquadID(*target));
	return true;
}

/**
 * Order a squad to dig a trench where it stands (mainly for automated tests; players press D).
 * @copydoc IConsoleCmdProc
 */
static bool ConRtsDig(std::span<std::string_view> argv)
{
	if (argv.empty()) {
		IConsolePrint(CC_HELP, "Order one of your squads (or an enemy test squad) to dig a trench where it stands. Usage: 'rts_dig <squad>'. Players can also select squads and press D.");
		return true;
	}
	if (argv.size() != 2) return false;

	auto id = ParseInteger<uint32_t>(argv[1], 0);
	if (!id.has_value() || !Squad::IsValidID(*id)) {
		IConsolePrint(CC_ERROR, "Squad does not exist.");
		return true;
	}

	Command<Commands::RtsDigTrench>::Post(STR_ERROR_RTS_CAN_T_DIG, SquadID(*id));
	return true;
}

/**
 * Remove all squads of the local company and all test enemies.
 * @copydoc IConsoleCmdProc
 */
static bool ConRtsClear(std::span<std::string_view> argv)
{
	if (argv.empty()) {
		IConsolePrint(CC_HELP, "Remove all squads of your company and all enemy test squads. Usage: 'rts_clear'.");
		return true;
	}

	std::vector<SquadID> ids;
	for (const Squad *sq : Squad::Iterate()) {
		if (sq->owner == _local_company || sq->owner == RTS_HOSTILE_OWNER) ids.push_back(sq->index);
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
		uint hp = 0;
		for (SoldierID id : sq->soldiers) hp += Soldier::Get(id)->hp;
		std::string owner = sq->owner == RTS_HOSTILE_OWNER ? std::string{"enemy"} : fmt::format("company {}", sq->owner + 1);
		IConsolePrint(CC_DEFAULT, "Squad {}: {}, {} x {}, {} hp, at {}x{}, {}{}{}", sq->index, owner, sq->soldiers.size(),
			RtsGetWeaponInfo(sq->weapon).name, hp, TileX(tile), TileY(tile), state_names[to_underlying(sq->state)],
			sq->dest == INVALID_TILE ? std::string{} : fmt::format(" to {}x{}", TileX(sq->dest), TileY(sq->dest)),
			sq->target == SquadID::Invalid() ? (sq->enemy == SquadID::Invalid() ? std::string{} : fmt::format(", fighting {}", sq->enemy)) : fmt::format(", attacking {}", sq->target));
		/* Where the soldiers are and how they are covered against the danger. */
		int32_t tx;
		int32_t ty;
		sq->GetThreatPoint(tx, ty);
		static const char * const cover_names[] = { "open", "trees", "building", "trench" };
		std::string cover;
		for (SoldierID id : sq->soldiers) {
			const Soldier *s = Soldier::Get(id);
			cover += fmt::format(" {}:{}", s->hp, cover_names[to_underlying(RtsGetCover(s->x, s->y, tx, ty).cover)]);
		}
		IConsolePrint(CC_DEFAULT, "  soldiers (hp:cover):{}{}", cover, sq->dig_tiles.empty() ? std::string{} : fmt::format(", digging {} tile(s)", sq->dig_tiles.size()));
	}
	uint trenches = 0;
	for (const auto &[tile, t] : _rts_trenches) {
		if (t.work >= RTS_TRENCH_WORK) trenches++;
	}
	IConsolePrint(CC_DEFAULT, "{} squad(s), {} soldier(s), {} damaged house(s), {} trench(es) ({} being dug), tick {}, checksum {:08x}", Squad::GetNumItems(), Soldier::GetNumItems(),
		_rts_house_damage.size(), trenches, _rts_trenches.size() - trenches, TimerGameTick::counter, RtsSyncChecksum());
	return true;
}

/** Register the console commands of the RTS fork. Called once from IConsoleStdLibRegister(). */
void RtsRegisterConsoleCommands()
{
	IConsole::CmdRegister("rts_version", ConRtsVersion);
	IConsole::CmdRegister("rts_spawn", ConRtsSpawn);
	IConsole::CmdRegister("rts_enemy", ConRtsEnemy);
	IConsole::CmdRegister("rts_attack", ConRtsAttack);
	IConsole::CmdRegister("rts_move", ConRtsMove);
	IConsole::CmdRegister("rts_dig", ConRtsDig);
	IConsole::CmdRegister("rts_clear", ConRtsClear);
	IConsole::CmdRegister("rts_info", ConRtsInfo);
}
