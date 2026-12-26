/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rts.cpp Common entry points of the OpenTTD RTS fork: console commands. */

#include "../stdafx.h"
#include "../command_func.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../console_func.h"
#include "../console_internal.h"
#include "../map_func.h"
#include "../openttd.h"
#include "../rev.h"
#include "../tile_map.h"
#include "../town.h"
#include "../core/string_consumer.hpp"
#include "../network/core/network_game_info.h"
#include "../timer/timer_game_tick.h"
#include "rts.h"
#include "rts_building.h"
#include "rts_civilian.h"
#include "rts_cmd.h"
#include "rts_combat.h"
#include "rts_cover.h"
#include "rts_gui.h"
#include "rts_pathfind.h"
#include "rts_town.h"
#include "rts_train.h"
#include "rts_unit.h"
#include "rts_vehicle.h"
#include "rts_ways.h"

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
 * Arguments: [<weapon>] [<soldiers>] [<tile x> <tile y>], or <vehicle> [<tile x> <tile y>].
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
	const std::optional<RtsUnitType> vehicle = arg < argv.size() ? RtsParseVehicle(argv[arg]) : std::nullopt;
	if (vehicle.has_value()) {
		arg++;
	} else if (arg < argv.size() && !ParseInteger<uint32_t>(argv[arg], 0).has_value()) {
		auto w = RtsParseWeapon(argv[arg]);
		if (!w.has_value()) {
			IConsolePrint(CC_ERROR, "Unknown unit '{}'. Squads: rifle, smg, mg, at, engineer. Vehicles: tank, car, apc, gun, spg.", argv[arg]);
			return true;
		}
		weapon = *w;
		arg++;
	}

	uint8_t soldiers = RTS_DEFAULT_SQUAD_SIZE;
	if (!vehicle.has_value() && (argv.size() - arg == 1 || argv.size() - arg == 3)) {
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

	if (vehicle.has_value()) {
		Command<Commands::RtsSpawnVehicle>::Post(STR_ERROR_RTS_CAN_T_SPAWN_SQUAD, tile, *vehicle, hostile);
		return true;
	}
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
		IConsolePrint(CC_HELP, "Or a vehicle: 'rts_spawn tank|car|apc|gun|spg [<tile x> <tile y>]'.");
		IConsolePrint(CC_HELP, "Weapons: rifle (default), smg, mg, at (rocket launchers against vehicles), engineer. Without a tile the squad appears in the middle of the screen. Default size: {}, maximum: {}.", RTS_DEFAULT_SQUAD_SIZE, RTS_MAX_SQUAD_SIZE);
		return true;
	}
	return RtsConsoleSpawn(argv, false);
}

/**
 * Buy an armoured train for the local company, like in the window of the depot.
 * @copydoc IConsoleCmdProc
 */
static bool ConRtsTrain(std::span<std::string_view> argv)
{
	if (argv.empty()) {
		IConsolePrint(CC_HELP, "Buy an armoured train in one of your rail depots. Usage: 'rts_train <tile x> <tile y> <car> [<car>...]'. Cars: gun, mg, troops.");
		return true;
	}
	if (argv.size() < 4 || argv.size() > 3 + RTS_MAX_TRAIN_CARS) return false;

	const TileIndex depot = ParseConsoleTile(argv[1], argv[2]);
	if (depot == INVALID_TILE) return true;
	std::vector<RtsUnitType> cars;
	for (std::string_view arg : argv.subspan(3)) {
		if (arg == "gun") {
			cars.push_back(RtsUnitType::TrainGun);
		} else if (arg == "mg") {
			cars.push_back(RtsUnitType::TrainMg);
		} else if (arg == "troops") {
			cars.push_back(RtsUnitType::TrainTroops);
		} else {
			IConsolePrint(CC_ERROR, "Unknown car '{}'. Cars: gun, mg, troops.", arg);
			return true;
		}
	}
	Command<Commands::RtsBuyTrain>::Post(STR_ERROR_RTS_CAN_T_BUY_TRAIN, depot, RtsPackCars(cars));
	return true;
}

/**
 * Spawn a test enemy squad, hostile to everybody.
 * @copydoc IConsoleCmdProc
 */
static bool ConRtsEnemy(std::span<std::string_view> argv)
{
	if (argv.empty()) {
		IConsolePrint(CC_HELP, "Spawn a grey enemy squad that fights everybody (test cheat). Usage: 'rts_enemy [<weapon>] [<soldiers>] [<tile x> <tile y>]'.");
		IConsolePrint(CC_HELP, "Or a vehicle: 'rts_enemy tank|car|apc|gun|spg [<tile x> <tile y>]'.");
		IConsolePrint(CC_HELP, "Weapons: rifle (default), smg, mg, at (rocket launchers against vehicles), engineer. Without a tile it appears in the middle of the screen. It holds its position; 'rts_move' can move it.");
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
		IConsolePrint(CC_HELP, "Send one of your squads (or an enemy test squad) to a tile. Usage: 'rts_move <squad> <tile x> <tile y> [walk]'. See 'rts_info' for squad numbers.");
		IConsolePrint(CC_HELP, "Infantry rides on your trains and road vehicles when that is clearly faster, unless you add 'walk'.");
		return true;
	}
	const bool walk_only = argv.size() == 5 && argv[4] == "walk";
	if (argv.size() != 4 && !walk_only) return false;

	auto id = ParseInteger<uint32_t>(argv[1], 0);
	if (!id.has_value() || !Squad::IsValidID(*id)) {
		IConsolePrint(CC_ERROR, "Squad does not exist.");
		return true;
	}
	TileIndex tile = ParseConsoleTile(argv[2], argv[3]);
	if (tile == INVALID_TILE) return true;

	Command<Commands::RtsMoveSquad>::Post(STR_ERROR_RTS_CAN_T_MOVE_SQUAD, SquadID(*id), tile, walk_only);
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
 * Order a squad to get into a carrier (mainly for automated tests).
 * @copydoc IConsoleCmdProc
 */
static bool ConRtsBoard(std::span<std::string_view> argv)
{
	if (argv.empty()) {
		IConsolePrint(CC_HELP, "Order one of your squads to get into an armoured personnel carrier. Usage: 'rts_board <squad> <carrier>'. Players can also right click on the carrier.");
		return true;
	}
	if (argv.size() != 3) return false;

	auto id = ParseInteger<uint32_t>(argv[1], 0);
	auto carrier = ParseInteger<uint32_t>(argv[2], 0);
	if (!id.has_value() || !Squad::IsValidID(*id) || !carrier.has_value() || !Squad::IsValidID(*carrier)) {
		IConsolePrint(CC_ERROR, "Squad does not exist.");
		return true;
	}

	Command<Commands::RtsBoard>::Post(STR_ERROR_RTS_CAN_T_BOARD, SquadID(*id), SquadID(*carrier));
	return true;
}

/**
 * Order a carrier to let its squad out (mainly for automated tests; players press U).
 * @copydoc IConsoleCmdProc
 */
static bool ConRtsUnload(std::span<std::string_view> argv)
{
	if (argv.empty()) {
		IConsolePrint(CC_HELP, "Order one of your armoured personnel carriers to let its squad out. Usage: 'rts_unload <carrier>'. Players can also select it and press U.");
		return true;
	}
	if (argv.size() != 2) return false;

	auto id = ParseInteger<uint32_t>(argv[1], 0);
	if (!id.has_value() || !Squad::IsValidID(*id)) {
		IConsolePrint(CC_ERROR, "Squad does not exist.");
		return true;
	}

	Command<Commands::RtsUnload>::Post(STR_ERROR_RTS_CAN_T_UNLOAD, SquadID(*id));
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
 * Name of the owner of a squad, a building or a town in the console.
 * @param owner The owner.
 * @return The text.
 */
static std::string RtsGetOwnerText(Owner owner)
{
	if (owner == RTS_HOSTILE_OWNER) return "enemy";
	if (owner == RTS_MILITIA_OWNER) return "militia";
	return fmt::format("company {}", owner + 1);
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
		if (sq->type == RtsUnitType::Train) hp = Soldier::Get(sq->soldiers.front())->hp; // One for all cars.
		std::string owner = RtsGetOwnerText(sq->owner);
		std::string fire;
		if (sq->IsAboard()) fire = fmt::format(", inside {}", sq->carrier);
		if (sq->board != SquadID::Invalid()) fire = fmt::format(", getting into {}", sq->board);
		if (sq->fire_civ != CivilianID::Invalid()) fire = fmt::format(", shooting at civilian {}", sq->fire_civ);
		if (sq->fire_tile != INVALID_TILE) fire = fmt::format(", shooting at house {}x{}", TileX(sq->fire_tile), TileY(sq->fire_tile));
		if (sq->bunker != RtsBuildingID::Invalid()) fire = fmt::format(", in pillbox {}", sq->bunker);
		if (sq->enter != RtsBuildingID::Invalid()) fire = fmt::format(", going to pillbox {}", sq->enter);
		if (sq->work != RtsBuildingID::Invalid()) fire = fmt::format(", working at building {}", sq->work);
		if (sq->way != INVALID_TILE) fire = fmt::format(", {} way {}x{} (work {})", sq->way_repair ? "repairing" : "blowing up", TileX(sq->way), TileY(sq->way), sq->way_work);
		static const char * const ride_names[] = { "", "going to", "waiting at", "getting in at", "riding from" };
		if (sq->ride_state != RtsRideState::None) {
			fire += fmt::format(", {} station {} to station {} for {}x{}", ride_names[to_underlying(sq->ride_state)], sq->ride_from, sq->ride_to,
				sq->GetOrderTile() == INVALID_TILE ? 0 : TileX(sq->GetOrderTile()), sq->GetOrderTile() == INVALID_TILE ? 0 : TileY(sq->GetOrderTile()));
			if (sq->ride_state == RtsRideState::Waiting) fire += fmt::format(" ({} of {} ticks)", sq->ride_wait, sq->ride_limit);
			if (sq->ride_vehicle != VehicleID::Invalid()) fire += fmt::format(" in vehicle {}", sq->ride_vehicle);
		}
		IConsolePrint(CC_DEFAULT, "Squad {}: {}, {} x {}, {} hp, at {}x{}, {}{}{}{}", sq->index, owner, sq->soldiers.size(),
			sq->IsVehicle() ? RtsGetVehicleInfo(sq->type).name : RtsGetWeaponInfo(sq->weapon).name, hp, TileX(tile), TileY(tile), state_names[to_underlying(sq->state)],
			sq->dest == INVALID_TILE ? std::string{} : fmt::format(" to {}x{}", TileX(sq->dest), TileY(sq->dest)),
			sq->target == SquadID::Invalid() ? (sq->enemy == SquadID::Invalid() ? std::string{} : fmt::format(", fighting {}", sq->enemy)) : fmt::format(", attacking {}", sq->target),
			fire);
		if (sq->IsVehicle()) continue;
		/* Where the soldiers are and how they are covered against the danger. */
		int32_t tx;
		int32_t ty;
		sq->GetThreatPoint(tx, ty);
		static const char * const cover_names[] = { "open", "trees", "building", "trench", "bunker" };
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
	IConsolePrint(CC_DEFAULT, "{} squad(s), {} soldier(s), {} civilian(s), {} damaged house(s), {} trench(es) ({} being dug), {} wreck(s), tick {}, checksum {:08x}", Squad::GetNumItems(), Soldier::GetNumItems(),
		Civilian::GetNumItems(), _rts_house_damage.size(), trenches, _rts_trenches.size() - trenches, _rts_wrecks.size(), TimerGameTick::counter, RtsSyncChecksum());
	return true;
}

/**
 * Order a squad to shoot at a civilian or a house on a tile (mainly for automated tests).
 * @copydoc IConsoleCmdProc
 */
static bool ConRtsFire(std::span<std::string_view> argv)
{
	if (argv.empty()) {
		IConsolePrint(CC_HELP, "Order one of your squads to shoot at a civilian or a house on a tile, like Shift + right click. Usage: 'rts_fire <squad> <tile x> <tile y>'.");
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

	CivilianID civ = CivilianID::Invalid();
	for (const Civilian *c : Civilian::Iterate()) {
		if (c->IsVisible() && c->GetTile() == tile) {
			civ = c->index;
			break;
		}
	}
	Command<Commands::RtsFireAt>::Post(STR_ERROR_RTS_CAN_T_SHOOT, SquadID(*id), civ, tile);
	return true;
}

/**
 * Show the civilians: how many there are and what they do.
 * @copydoc IConsoleCmdProc
 */
static bool ConRtsCivilians(std::span<std::string_view> argv)
{
	if (argv.empty()) {
		IConsolePrint(CC_HELP, "Show how many civilians are outside, fleeing and hiding, per town. Usage: 'rts_civilians [list]'.");
		return true;
	}

	static const char * const state_names[] = { "walking", "going home", "fleeing", "hiding" };
	static_assert(std::size(state_names) == to_underlying(CivilianState::End));
	std::array<uint, to_underlying(CivilianState::End)> total{};
	std::map<TownID, std::array<uint, to_underlying(CivilianState::End)>> per_town;
	for (const Civilian *c : Civilian::Iterate()) {
		total[to_underlying(c->state)]++;
		per_town[c->town][to_underlying(c->state)]++;
	}
	if (argv.size() > 1 && argv[1] == "list") {
		for (const Civilian *c : Civilian::Iterate()) {
			TileIndex tile = c->GetTile();
			IConsolePrint(CC_DEFAULT, "Civilian {}: town {}, {}, {} hp, at {}x{}, timer {}, house {}", c->index, c->town, state_names[to_underlying(c->state)], c->hp, TileX(tile), TileY(tile), c->timer, c->house == INVALID_TILE ? std::string{"-"} : fmt::format("{}x{}", TileX(c->house), TileY(c->house)));
		}
	}
	for (const auto &[town, counts] : per_town) {
		const Town *t = Town::GetIfValid(town);
		if (t == nullptr) continue;
		std::string rating = (Company::IsValidID(_local_company) && t->have_ratings.Test(_local_company)) ? fmt::format(", your rating {}", t->ratings[_local_company]) : std::string{};
		IConsolePrint(CC_DEFAULT, "Town {} at {}x{} (population {}): {} walking, {} going home, {} fleeing, {} hiding{}", town,
			TileX(t->xy), TileY(t->xy), t->cache.population, counts[0], counts[1], counts[2], counts[3], rating);
	}
	IConsolePrint(CC_DEFAULT, "{} civilian(s): {} walking, {} going home, {} fleeing, {} hiding", Civilian::GetNumItems(), total[0], total[1], total[2], total[3]);
	return true;
}

/**
 * Describe the units being trained at a place.
 * @param p The place.
 * @return The text, empty if there is nothing to tell.
 */
static std::string RtsGetProductionText(const RtsProduction &p)
{
	std::string text;
	for (const RtsOrder &order : p.queue) text += fmt::format("{}{}", text.empty() ? ", training: " : ", ", RtsGetHireInfo(order.hire).name);
	if (!p.queue.empty()) text += fmt::format(" ({}/{})", p.progress, p.queue.front().GetTicks());
	if (std::ranges::any_of(p.stock, [](uint16_t amount) { return amount > 0; })) text += fmt::format(", stock {}+{}", p.stock[0], p.stock[1]);
	if (p.rally != INVALID_TILE) text += fmt::format(", rally {}x{}", TileX(p.rally), TileY(p.rally));
	return text;
}

/**
 * Show who holds the towns, or take the first town.
 * @copydoc IConsoleCmdProc
 */
static bool ConRtsTowns(std::span<std::string_view> argv)
{
	if (argv.empty()) {
		IConsolePrint(CC_HELP, "Show who holds the towns, or choose your first town. Usage: 'rts_towns [claim <town>]'.");
		return true;
	}
	if (argv.size() == 3 && argv[1] == "claim") {
		auto id = ParseInteger<uint32_t>(argv[2], 0);
		if (!id.has_value() || !Town::IsValidID(*id)) {
			IConsolePrint(CC_ERROR, "Town does not exist.");
			return true;
		}
		Command<Commands::RtsClaimTown>::Post(STR_ERROR_RTS_CAN_T_CLAIM, TownID(*id));
		return true;
	}
	if (argv.size() != 1) return false;

	for (const auto &[id, state] : _rts_towns) {
		const Town *t = Town::GetIfValid(id);
		if (t == nullptr) continue;
		IConsolePrint(CC_DEFAULT, "Town {} at {}x{} (population {}): {}{}{}{}", id, TileX(t->xy), TileY(t->xy), t->cache.population,
			state.IsNeutral() ? std::string{"neutral"} : RtsGetOwnerText(state.owner),
			state.captor == CompanyID::Invalid() ? std::string{} : fmt::format(", being captured by {} ({}/{})", RtsGetOwnerText(state.captor), state.progress_capture, RTS_CAPTURE_WORK),
			state.IsNeutral() ? std::string{} : fmt::format(", income {}", static_cast<int64_t>(RtsGetTownIncome(state))),
			RtsGetProductionText(state));
	}
	for (const Company *c : Company::Iterate()) {
		IConsolePrint(CC_DEFAULT, "{}: money {}, a minute: income {}, army {}", RtsGetOwnerText(c->index), static_cast<int64_t>(c->money),
			static_cast<int64_t>(RtsGetIncome(c->index)), static_cast<int64_t>(RtsGetArmyUpkeep(c->index)));
	}
	return true;
}

/**
 * Show the military buildings.
 * @copydoc IConsoleCmdProc
 */
static bool ConRtsBuildings(std::span<std::string_view> argv)
{
	if (argv.empty()) {
		IConsolePrint(CC_HELP, "List the military buildings. Usage: 'rts_buildings'.");
		return true;
	}

	for (const RtsBuilding *b : RtsBuilding::Iterate()) {
		const RtsBuildingInfo &info = b->GetInfo();
		const Squad *garrison = b->type == RtsBuildingType::Pillbox ? RtsGetGarrison(b) : nullptr;
		IConsolePrint(CC_DEFAULT, "Building {}: {} at {}x{}, {}, built {}/{}, {}/{} hp{}{}", b->index, info.name, TileX(b->tile), TileY(b->tile),
			RtsGetOwnerText(b->GetOwner()), b->work, info.work, b->hp, info.hp,
			garrison == nullptr ? std::string{} : fmt::format(", squad {} inside", garrison->index), RtsGetProductionText(*b));
	}
	IConsolePrint(CC_DEFAULT, "{} building(s)", RtsBuilding::GetNumItems());
	return true;
}

/**
 * Order a squad of engineers to build something (mainly for automated tests).
 * @copydoc IConsoleCmdProc
 */
static bool ConRtsBuild(std::span<std::string_view> argv)
{
	if (argv.empty()) {
		IConsolePrint(CC_HELP, "Order a squad of engineers to build. Usage: 'rts_build <squad> barracks|workshop|depot|pillbox <tile x> <tile y>'.");
		return true;
	}
	if (argv.size() != 5) return false;

	auto id = ParseInteger<uint32_t>(argv[1], 0);
	auto type = RtsParseBuilding(argv[2]);
	if (!id.has_value() || !Squad::IsValidID(*id) || !type.has_value()) {
		IConsolePrint(CC_ERROR, "Squad or kind of building does not exist.");
		return true;
	}
	TileIndex tile = ParseConsoleTile(argv[3], argv[4]);
	if (tile == INVALID_TILE) return true;

	Command<Commands::RtsBuild>::Post(STR_ERROR_RTS_CAN_T_BUILD, tile, *type, SquadID(*id));
	return true;
}

/**
 * Order engineers to blow up or repair a road, track or bridge, or list the damaged ones (mainly for automated tests).
 * @copydoc IConsoleCmdProc
 */
static bool ConRtsWay(std::span<std::string_view> argv)
{
	if (argv.empty()) {
		IConsolePrint(CC_HELP, "Blow up or repair a road, track or bridge. Usage: 'rts_way demolish|repair <squad> <tile x> <tile y>'.");
		IConsolePrint(CC_HELP, "List the damaged ones and the charges. Usage: 'rts_way'.");
		return true;
	}
	if (argv.size() == 1) {
		for (const auto &[tile, w] : _rts_ways) {
			IConsolePrint(CC_DEFAULT, "Way {}x{}: damage {} of {}, {}, work {} of {}", TileX(tile), TileY(tile), w.damage, RtsGetWayHitPoints(tile), w.broken ? "broken" : "usable", w.work, RtsGetWayRepairWork(tile));
		}
		for (const RtsCharge &c : _rts_charges) IConsolePrint(CC_DEFAULT, "Charge at {}x{}: {} ticks", TileX(c.tile), TileY(c.tile), c.fuse);
		return true;
	}
	if (argv.size() != 5) return false;

	auto id = ParseInteger<uint32_t>(argv[2], 0);
	if (!id.has_value() || !Squad::IsValidID(*id)) {
		IConsolePrint(CC_ERROR, "Squad does not exist.");
		return true;
	}
	TileIndex tile = ParseConsoleTile(argv[3], argv[4]);
	if (tile == INVALID_TILE) return true;

	if (argv[1] == "demolish") {
		Command<Commands::RtsDemolish>::Post(STR_ERROR_RTS_CAN_T_BLOW_UP, SquadID(*id), tile);
	} else if (argv[1] == "repair") {
		Command<Commands::RtsRepairWay>::Post(STR_ERROR_RTS_CAN_T_REPAIR, SquadID(*id), tile);
	} else {
		return false;
	}
	return true;
}

/**
 * Send a squad to a building: engineers work at it, others get into a pillbox (mainly for automated tests).
 * @copydoc IConsoleCmdProc
 */
static bool ConRtsEnter(std::span<std::string_view> argv)
{
	if (argv.empty()) {
		IConsolePrint(CC_HELP, "Send a squad to a building, like a right click on it: engineers build or repair it, others get into a pillbox. Usage: 'rts_enter <squad> <building>'.");
		return true;
	}
	if (argv.size() != 3) return false;

	auto id = ParseInteger<uint32_t>(argv[1], 0);
	auto building = ParseInteger<uint32_t>(argv[2], 0);
	if (!id.has_value() || !building.has_value() || !Squad::IsValidID(*id) || !RtsBuilding::IsValidID(*building)) {
		IConsolePrint(CC_ERROR, "Squad or building does not exist.");
		return true;
	}
	if (Squad::Get(*id)->weapon == RtsWeapon::Engineer && RtsBuilding::Get(*building)->NeedsWork()) {
		Command<Commands::RtsWork>::Post(STR_ERROR_RTS_CAN_T_WORK, SquadID(*id), RtsBuildingID(*building));
	} else {
		Command<Commands::RtsEnter>::Post(STR_ERROR_RTS_CAN_T_BOARD, SquadID(*id), RtsBuildingID(*building));
	}
	return true;
}

/**
 * Hire a unit, or choose where new units go (mainly for automated tests).
 * @copydoc IConsoleCmdProc
 */
static bool ConRtsHire(std::span<std::string_view> argv)
{
	if (argv.empty()) {
		IConsolePrint(CC_HELP, "Hire a unit in a building or a town. Usage: 'rts_hire town|building <number> <unit>', 'rts_hire town|building <number> rally <tile x> <tile y>' or 'rts_hire town|building <number> cancel <position>'.");
		IConsolePrint(CC_HELP, "Units: rifle, smg, mg, at, engineer, tank, car, apc, gun, spg.");
		return true;
	}
	if (argv.size() < 4 || (argv[1] != "town" && argv[1] != "building")) return false;

	auto id = ParseInteger<uint32_t>(argv[2], 0);
	const bool in_town = argv[1] == "town";
	if (!id.has_value() || !(in_town ? Town::IsValidID(*id) : RtsBuilding::IsValidID(*id))) {
		IConsolePrint(CC_ERROR, "Town or building does not exist.");
		return true;
	}
	const TownID town = in_town ? TownID(*id) : TownID::Invalid();
	const RtsBuildingID building = in_town ? RtsBuildingID::Invalid() : RtsBuildingID(*id);

	if (argv[3] == "rally") {
		if (argv.size() != 6) return false;
		TileIndex tile = ParseConsoleTile(argv[4], argv[5]);
		if (tile != INVALID_TILE) Command<Commands::RtsSetRally>::Post(STR_ERROR_RTS_CAN_T_SET_RALLY, building, town, tile);
		return true;
	}
	if (argv[3] == "cancel") {
		if (argv.size() != 5) return false;
		auto position = ParseInteger<uint8_t>(argv[4], 0);
		if (position.has_value()) Command<Commands::RtsCancelHire>::Post(STR_ERROR_RTS_CAN_T_CANCEL, building, town, *position);
		return true;
	}
	auto hire = RtsParseHire(argv[3]);
	if (!hire.has_value()) {
		IConsolePrint(CC_ERROR, "Unknown unit '{}'.", argv[3]);
		return true;
	}
	Command<Commands::RtsHire>::Post(STR_ERROR_RTS_CAN_T_HIRE, building, town, *hire);
	return true;
}

/** Register the console commands of the RTS fork. Called once from IConsoleStdLibRegister(). */
void RtsRegisterConsoleCommands()
{
	IConsole::CmdRegister("rts_version", ConRtsVersion);
	IConsole::CmdRegister("rts_spawn", ConRtsSpawn);
	IConsole::CmdRegister("rts_train", ConRtsTrain);
	IConsole::CmdRegister("rts_enemy", ConRtsEnemy);
	IConsole::CmdRegister("rts_attack", ConRtsAttack);
	IConsole::CmdRegister("rts_move", ConRtsMove);
	IConsole::CmdRegister("rts_dig", ConRtsDig);
	IConsole::CmdRegister("rts_board", ConRtsBoard);
	IConsole::CmdRegister("rts_unload", ConRtsUnload);
	IConsole::CmdRegister("rts_clear", ConRtsClear);
	IConsole::CmdRegister("rts_info", ConRtsInfo);
	IConsole::CmdRegister("rts_fire", ConRtsFire);
	IConsole::CmdRegister("rts_civilians", ConRtsCivilians);
	IConsole::CmdRegister("rts_towns", ConRtsTowns);
	IConsole::CmdRegister("rts_buildings", ConRtsBuildings);
	IConsole::CmdRegister("rts_build", ConRtsBuild);
	IConsole::CmdRegister("rts_enter", ConRtsEnter);
	IConsole::CmdRegister("rts_way", ConRtsWay);
	IConsole::CmdRegister("rts_hire", ConRtsHire);
}
