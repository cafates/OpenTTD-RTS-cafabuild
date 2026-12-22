/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */


/**
 * @file rts_town.cpp Towns as the goal of the war: who holds them, how they are captured, their militia and income.
 *
 * Infantry that stands near the centre of a town captures it. Any living enemy unit of the
 * holder (or a second attacker) near the centre stops the capture; when nobody attacks, the
 * progress is lost again. Neutral towns are defended by a militia, by the size of the town.
 *
 * Everything here runs in the game loop on every client: integer maths only, and pools and
 * maps are always processed in the same order.
 */

#include "../stdafx.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../debug.h"
#include "../gfx_func.h"
#include "../landscape.h"
#include "../map_func.h"
#include "../news_func.h"
#include "../settings_type.h"
#include "../strings_func.h"
#include "../texteff.hpp"
#include "../town.h"
#include "../viewport_func.h"
#include "../window_func.h"
#include "../timer/timer.h"
#include "../timer/timer_game_tick.h"
#include "rts_gui.h"
#include "rts_pathfind.h"
#include "rts_town.h"
#include "rts_unit.h"
#include "rts_vehicle.h"

#include "table/strings.h"

#include "../safeguards.h"

std::map<TownID, RtsTown> _rts_towns;

/** How often (in ticks) the captures are looked at. */
static constexpr uint RTS_CAPTURE_INTERVAL = 8;
/** Units this close to the centre of a town take part in its capture and defence (tiles, along X plus along Y). */
static constexpr uint RTS_CAPTURE_DISTANCE = 6;
/** More soldiers than this do not capture any faster. */
static constexpr uint RTS_CAPTURE_MAX_SOLDIERS = 12;
/** Without attackers, the progress of a capture is lost like this many soldiers would gain it. */
static constexpr uint RTS_CAPTURE_DECAY = 6;
/** A town that likes a company less than this is captured at half the speed. */
static constexpr int RTS_CAPTURE_BAD_RATING = RATING_VERYPOOR;

/** Towns pay their owner, and companies pay their army, this often (in ticks): once a minute. */
static constexpr uint RTS_INCOME_INTERVAL = 30 * Ticks::DAY_TICKS;
/** Income per inhabitant every time. */
static constexpr int RTS_INCOME_PER_PERSON = 1;

/** Nobody can choose a bigger town as first town, unless all free towns are bigger. */
static constexpr uint32_t RTS_FIRST_TOWN_POPULATION = 500;

/** The militia comes back after this many days without strangers around (about 5 minutes). */
static constexpr uint8_t RTS_MILITIA_WAIT_DAYS = 150;
/** Nobody but the militia may be this close to the centre for that (RTS units, 12 tiles). */
static constexpr int RTS_MILITIA_QUIET_DISTANCE = 12 * RTS_TILE_UNITS;

/** Military buildings can stand this much further out than the town itself, in tiles. */
static constexpr uint RTS_BUILD_TOWN_MARGIN = 12;

/** The owner is told about an attack on the same town at most this often (in ticks): once a minute. */
static constexpr uint64_t RTS_ATTACK_NEWS_INTERVAL = 30 * Ticks::DAY_TICKS;

/** When the local player was told about an attack on a town. Not part of the game state. */
static std::map<TownID, uint64_t> _rts_attack_news;
/** Was the local player told how to choose a first town? Not part of the game state. */
static bool _rts_told_to_claim = false;

/**
 * What the war knows about a town.
 * @param town The town.
 * @return The state, or \c nullptr if there is none yet.
 */
const RtsTown *RtsGetTown(TownID town)
{
	auto it = _rts_towns.find(town);
	return it == _rts_towns.end() ? nullptr : &it->second;
}

/**
 * Who holds a town?
 * @param town The town.
 * @return The company, or #RTS_MILITIA_OWNER.
 */
Owner RtsGetTownOwner(TownID town)
{
	const RtsTown *t = RtsGetTown(town);
	return t == nullptr ? RTS_MILITIA_OWNER : t->owner;
}

/**
 * Does a company hold any town?
 * @param owner The company.
 * @return \c true if it does.
 */
bool RtsHasTown(Owner owner)
{
	return std::ranges::any_of(_rts_towns, [owner](const auto &it) { return it.second.owner == owner; });
}

/**
 * How big can the first town of a company be? Bigger ones must be captured.
 * When no free town is small enough, the smallest one can be chosen, so everybody can start.
 * @return The largest population.
 */
uint32_t RtsGetFirstTownLimit()
{
	uint32_t smallest = UINT32_MAX;
	for (const auto &[town, t] : _rts_towns) {
		if (t.IsFree() && Town::IsValidID(town)) smallest = std::min(smallest, Town::Get(town)->cache.population);
	}
	return smallest == UINT32_MAX ? RTS_FIRST_TOWN_POPULATION : std::max(smallest, RTS_FIRST_TOWN_POPULATION);
}

/**
 * Money a town pays its owner once a minute. A town that hates its owner pays down to half of it.
 * @param t The town.
 * @return The money.
 */
Money RtsGetTownIncome(const RtsTown &t)
{
	const Town *town = Town::GetIfValid(t.town);
	if (town == nullptr) return 0;
	const int rating = Company::IsValidID(t.owner) ? town->ratings[t.owner] : 0;
	return static_cast<int64_t>(town->cache.population) * RTS_INCOME_PER_PERSON * (100 + std::min(rating, 0) / 20) / 100;
}

/**
 * Money a company gets from all its towns once a minute.
 * @param owner The company.
 * @return The money.
 */
Money RtsGetIncome(Owner owner)
{
	Money income = 0;
	for (const auto &[town, t] : _rts_towns) {
		if (t.owner == owner) income += RtsGetTownIncome(t);
	}
	return income;
}

/**
 * Money a company pays for all its squads and vehicles once a minute.
 * @param owner The company.
 * @return The money.
 */
Money RtsGetArmyUpkeep(Owner owner)
{
	Money upkeep = 0;
	for (const Squad *sq : Squad::Iterate()) {
		if (sq->owner == owner) upkeep += RtsGetUpkeep(sq);
	}
	return upkeep;
}

/**
 * Where the flag of a town stands: on top of the name of the town, so the houses never hide it.
 * @param town The town, must exist.
 * @return The foot of the pole, in viewport coordinates.
 */
Point RtsGetFlagPoint(TownID town)
{
	const TrackedViewportSign &sign = Town::Get(town)->cache.sign;
	return { sign.center - 8 * static_cast<int>(ZOOM_BASE), sign.top };
}

/**
 * How far from the centre of a town its barracks and workshops can stand.
 * @param town The town, must exist.
 * @return The distance in tiles.
 */
uint RtsGetBuildRadius(TownID town)
{
	const uint32_t zone2 = Town::Get(town)->cache.squared_town_zone_radius[to_underlying(HouseZone::TownEdge)];
	return RTS_BUILD_TOWN_MARGIN + static_cast<uint>(RtsIntSqrt(zone2));
}

/**
 * Redraw the flag, the capture bar and the name of a town.
 * @param town The town.
 */
static void RtsMarkTownDirty(TownID town)
{
	const Town *t = Town::GetIfValid(town);
	if (t == nullptr) return;
	const Point pt = RtsGetFlagPoint(town);
	constexpr int zb = static_cast<int>(ZOOM_BASE);
	MarkAllViewportsDirty(pt.x - 20 * zb, pt.y - 44 * zb, pt.x + 24 * zb, pt.y + 4 * zb);
	t->cache.sign.MarkDirty();
}

/**
 * How many squads of militia a town has, and how big they are.
 * @param population The population of the town.
 * @return Number of squads and soldiers in each squad.
 */
static std::pair<uint, uint8_t> RtsGetMilitiaSize(uint32_t population)
{
	if (population < 150) return { 0, 0 };
	if (population < 600) return { 1, 4 };
	if (population < 1500) return { 1, 6 };
	if (population < 4000) return { 2, 6 };
	return { 3, 6 };
}

/**
 * Remove the militia of a town.
 * @param town The town.
 */
static void RtsRemoveMilitia(TownID town)
{
	for (Squad *sq : Squad::Iterate()) {
		if (sq->owner != RTS_MILITIA_OWNER || sq->town != town) continue;
		RtsOnSquadOrderChanged(sq);
		delete sq;
	}
}

/**
 * The people of a neutral town form a militia.
 * @param town The town.
 */
static void RtsSpawnMilitia(TownID town)
{
	const Town *t = Town::Get(town);
	const auto [squads, size] = RtsGetMilitiaSize(t->cache.population);
	/* Around the centre, looking away from it. */
	static const struct {
		int8_t x; ///< Offset from the centre along X, in tiles.
		int8_t y; ///< Offset from the centre along Y, in tiles.
		Direction facing; ///< Where the squad looks.
	} places[] = { { 1, 1, Direction::S }, { -2, 1, Direction::E }, { 1, -2, Direction::W } };
	static_assert(std::size(places) == 3);

	for (uint i = 0; i < squads; i++) {
		if (!Squad::CanAllocateItem() || !Soldier::CanAllocateItem(size)) return;
		const TileIndex place = TileAddWrap(t->xy, places[i].x, places[i].y);
		const TileIndex tile = place == INVALID_TILE ? INVALID_TILE : RtsNearestWalkableTile(place, 3);
		if (tile == INVALID_TILE) continue;
		Squad *sq = RtsCreateSquad(RTS_MILITIA_OWNER, tile, RtsWeapon::Rifle, size);
		sq->town = town;
		sq->facing = places[i].facing;
	}
}

/**
 * A town gets a new owner.
 * @param t The town.
 * @param owner The company, or #RTS_MILITIA_OWNER.
 */
void RtsSetTownOwner(RtsTown &t, Owner owner)
{
	const Owner old_owner = t.owner;
	if (Company::IsValidID(old_owner)) {
		t.Refund(old_owner);
		if (Company::IsValidID(owner)) RtsCaptureBuildings(t.town, old_owner, owner);
	} else {
		RtsRemoveMilitia(t.town);
	}
	t.queue.clear();
	t.progress = 0;
	t.rally = INVALID_TILE;
	t.owner = owner;
	t.captor = CompanyID::Invalid();
	t.progress_capture = 0;
	t.militia_wait = 0;
	RtsMarkTownDirty(t.town);
	InvalidateWindowData(WindowClass::RtsTown, t.town);
	SetWindowClassesDirty(WindowClass::RtsBuilding);
	SetWindowDirty(WindowClass::SmallMap, 0);
	Debug(Facility::Misc, Severity::Debug1, "[rts] tick {}: town {} goes from {} to {}", TimerGameTick::counter, t.town, old_owner, owner);
}

/** Who is close to the centre of a town. */
struct RtsTownParty {
	uint soldiers = 0; ///< Living infantry.
	bool present = false; ///< Is there any unit, also a vehicle?
};

/**
 * Tell the owner of a town that it is under attack.
 * @param t The town.
 */
static void RtsAttackNews(const RtsTown &t)
{
	if (t.owner != _local_company || !Company::IsValidID(_local_company)) return;
	auto it = _rts_attack_news.find(t.town);
	if (it != _rts_attack_news.end() && TimerGameTick::counter - it->second < RTS_ATTACK_NEWS_INTERVAL) return;
	_rts_attack_news[t.town] = TimerGameTick::counter;
	AddTileNewsItem(GetEncodedString(STR_NEWS_RTS_TOWN_ATTACKED, t.town, t.captor), NewsType::General, Town::Get(t.town)->xy);
}

/** Look who stands in the centres of the towns, and move the captures on. */
static void RtsCaptureTick()
{
	/* Who is where. */
	std::map<TownID, std::map<Owner, RtsTownParty>> parties;
	for (const Squad *sq : Squad::Iterate()) {
		if (sq->IsAboard()) continue;
		const Town *town = CalcClosestTownFromTile(sq->GetTile(), RTS_CAPTURE_DISTANCE);
		if (town == nullptr) continue;
		RtsTownParty &party = parties[town->index][sq->owner];
		party.present = true;
		if (!sq->IsVehicle()) party.soldiers += static_cast<uint>(sq->soldiers.size());
	}

	for (auto &[town, t] : _rts_towns) {
		auto here = parties.find(town);
		if (here == parties.end() && t.progress_capture == 0) continue;

		bool defended = false;
		uint attackers = 0;
		CompanyID captor = CompanyID::Invalid();
		uint soldiers = 0;
		if (here != parties.end()) {
			for (const auto &[owner, party] : here->second) {
				if (owner == t.owner) {
					defended = true;
					continue;
				}
				attackers++;
				if (Company::IsValidID(owner) && party.soldiers > 0) {
					captor = owner;
					soldiers = party.soldiers;
				}
			}
		}

		const uint16_t old_progress = t.progress_capture;
		if (attackers == 0) {
			/* Nobody attacks: back to normal, faster when the owner is there. */
			const uint loss = (defended ? 2 : 1) * RTS_CAPTURE_DECAY * RTS_CAPTURE_INTERVAL;
			t.progress_capture = static_cast<uint16_t>(t.progress_capture > loss ? t.progress_capture - loss : 0);
		} else if (!defended && attackers == 1 && captor != CompanyID::Invalid()) {
			uint gain = std::min(soldiers, RTS_CAPTURE_MAX_SOLDIERS) * RTS_CAPTURE_INTERVAL;
			if (Town::Get(town)->ratings[captor] < RTS_CAPTURE_BAD_RATING) gain /= 2;
			if (t.captor != captor && t.progress_capture > 0) {
				/* First undo what another company did. */
				t.progress_capture = static_cast<uint16_t>(t.progress_capture > gain ? t.progress_capture - gain : 0);
			} else {
				t.captor = captor;
				if (t.progress_capture == 0) RtsAttackNews(t);
				t.progress_capture = static_cast<uint16_t>(std::min<uint>(RTS_CAPTURE_WORK, t.progress_capture + gain));
			}
		}
		if (t.progress_capture == 0) t.captor = CompanyID::Invalid();

		if (t.progress_capture >= RTS_CAPTURE_WORK) {
			const CompanyID winner = t.captor;
			const Owner loser = t.owner;
			RtsSetTownOwner(t, winner);
			if (Company::IsValidID(loser)) {
				AddTileNewsItem(GetEncodedString(STR_NEWS_RTS_TOWN_CAPTURED_FROM, winner, town, loser), NewsType::General, Town::Get(town)->xy);
			} else {
				AddTileNewsItem(GetEncodedString(STR_NEWS_RTS_TOWN_CAPTURED, winner, town), NewsType::General, Town::Get(town)->xy);
			}
		} else if (t.progress_capture != old_progress) {
			RtsMarkTownDirty(town);
			SetWindowDirty(WindowClass::RtsTown, town);
		}
	}
}

/** The towns pay their owners. */
static void RtsIncomeTick()
{
	for (const auto &[town, t] : _rts_towns) {
		if (!Company::IsValidID(t.owner)) continue;
		const Money income = RtsGetTownIncome(t);
		if (income <= 0) continue;
		SubtractMoneyFromCompany(t.owner, CommandCost(ExpensesType::Other, -income));
		if (t.owner == _local_company) {
			const TileIndex tile = Town::Get(town)->xy;
			const int x = TileX(tile) * TILE_SIZE;
			const int y = TileY(tile) * TILE_SIZE;
			ShowCostOrIncomeAnimation(x, y, GetSlopePixelZ(x, y), -income);
		}
	}
}

/** The companies pay their armies. An army fights on when there is no money: its owner gets into debt. */
static void RtsUpkeepTick()
{
	for (const Company *c : Company::Iterate()) {
		const Money upkeep = RtsGetArmyUpkeep(c->index);
		if (upkeep <= 0) continue;
		const bool had_money = c->money >= 0;
		SubtractMoneyFromCompany(c->index, CommandCost(ExpensesType::Property, upkeep));
		if (had_money && c->money < 0 && c->index == _local_company && !_settings_game.difficulty.infinite_money) {
			AddNewsItem(GetEncodedString(STR_NEWS_RTS_IN_DEBT), NewsType::General, NewsStyle::Small, {NewsFlag::InColour});
		}
	}
}

/** Once a day: new and removed towns, and the militia. */
static void RtsTownDailyLoop()
{
	if (_rts_towns.empty()) _rts_told_to_claim = false; // A new game.

	std::erase_if(_rts_towns, [](const auto &it) {
		if (Town::IsValidID(it.first)) return false;
		RtsRemoveMilitia(it.first);
		return true;
	});
	for (const Town *town : Town::Iterate()) {
		auto [it, inserted] = _rts_towns.try_emplace(town->index);
		if (!inserted) continue;
		it->second.town = town->index;
		RtsSpawnMilitia(town->index);
	}

	/* The militia is formed again some time after the last fight. */
	std::map<TownID, uint> militia;
	for (const Squad *sq : Squad::Iterate()) {
		if (sq->owner == RTS_MILITIA_OWNER) militia[sq->town] += static_cast<uint>(sq->soldiers.size());
	}
	for (auto &[town, t] : _rts_towns) {
		if (!t.IsNeutral()) continue;
		const Town *tn = Town::Get(town);
		const auto [squads, size] = RtsGetMilitiaSize(tn->cache.population);
		auto it = militia.find(town);
		if ((it == militia.end() ? 0 : it->second) >= squads * size) {
			t.militia_wait = 0;
			continue;
		}
		const int32_t cx = TileX(tn->xy) * RTS_TILE_UNITS;
		const int32_t cy = TileY(tn->xy) * RTS_TILE_UNITS;
		bool quiet = true;
		for (const Squad *sq : Squad::Iterate()) {
			if (sq->owner != RTS_MILITIA_OWNER && RtsDistanceSquared(sq->x, sq->y, cx, cy) < static_cast<int64_t>(RTS_MILITIA_QUIET_DISTANCE) * RTS_MILITIA_QUIET_DISTANCE) {
				quiet = false;
				break;
			}
		}
		if (!quiet) {
			t.militia_wait = 0;
			continue;
		}
		if (++t.militia_wait < RTS_MILITIA_WAIT_DAYS) continue;
		t.militia_wait = 0;
		RtsRemoveMilitia(town);
		RtsSpawnMilitia(town);
	}

	/* A new player does not know yet what to do. */
	if (!_rts_told_to_claim && Company::IsValidID(_local_company)) {
		_rts_told_to_claim = true;
		if (!RtsHasTown(_local_company)) AddNewsItem(GetEncodedString(STR_NEWS_RTS_CHOOSE_TOWN, RtsGetFirstTownLimit()), NewsType::General, NewsStyle::Small, {NewsFlag::InColour});
	}
}

/** Run one game tick of all towns. */
void RtsTownTick()
{
	if (TimerGameTick::counter % Ticks::DAY_TICKS == 0) RtsTownDailyLoop();
	if (TimerGameTick::counter % RTS_CAPTURE_INTERVAL == 0) RtsCaptureTick();
	if (TimerGameTick::counter % RTS_INCOME_INTERVAL == 0) {
		RtsIncomeTick();
		RtsUpkeepTick();
	}
	for (auto &[town, t] : _rts_towns) {
		if (!t.queue.empty() && Company::IsValidID(t.owner) && Town::IsValidID(town)) t.Tick(t.owner, TileArea(Town::Get(town)->xy, 1, 1));
	}
}

/**
 * Mix the towns into the network checksum.
 * @param hash The checksum so far.
 * @return The new checksum.
 */
uint32_t RtsTownChecksum(uint32_t hash)
{
	for (const auto &[town, t] : _rts_towns) {
		for (uint32_t v : { static_cast<uint32_t>(town.base()), static_cast<uint32_t>(t.owner.base()), static_cast<uint32_t>(t.captor.base()),
				static_cast<uint32_t>(t.progress_capture), static_cast<uint32_t>(t.militia_wait) }) {
			hash = RtsMixChecksum(hash, v);
		}
		hash = t.Checksum(hash);
	}
	return hash;
}

/** Remove what does not fit together after loading a damaged savegame. */
void RtsTownAfterLoad()
{
	_rts_attack_news.clear();
	_rts_told_to_claim = false;
	std::erase_if(_rts_towns, [](const auto &it) { return !Town::IsValidID(it.first); });
	for (auto &[town, t] : _rts_towns) {
		if (!Company::IsValidID(t.owner)) t.owner = RTS_MILITIA_OWNER;
		if (!Company::IsValidID(t.captor)) {
			t.captor = CompanyID::Invalid();
			t.progress_capture = 0;
		}
		std::erase_if(t.queue, [](const RtsOrder &order) { return order.hire >= RtsHire::End; });
	}
}

/**
 * A company is removed or bought: its towns become neutral or change owner.
 * @param old_owner The company that goes away.
 * @param new_owner The company that takes over, or INVALID_OWNER.
 */
void RtsTownsChangeOwnership(CompanyID old_owner, CompanyID new_owner)
{
	for (auto &[town, t] : _rts_towns) {
		if (t.captor == old_owner) {
			t.captor = CompanyID::Invalid();
			t.progress_capture = 0;
		}
		if (t.owner != old_owner) continue;
		if (new_owner == INVALID_OWNER) {
			t.queue.clear(); // Nobody to give the money back to.
			RtsSetTownOwner(t, RTS_MILITIA_OWNER);
		} else {
			t.owner = new_owner;
			RtsMarkTownDirty(town);
		}
	}
}
