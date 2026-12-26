/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_sl.cpp Saving and loading of the RTS units.
 *
 * The fork does not touch the upstream savegame version (SaveLoadVersion). Instead:
 *  - all RTS chunks are "table" chunks: they store the names of their fields, so fields
 *    can be added later and old savegames still load (missing fields keep their defaults);
 *  - the RTSV chunk stores the RTS savegame version, for conversions that need more than that.
 * Savegames without RTS chunks (vanilla OpenTTD, or before M1) load with no units.
 *
 * The same code sends the game to clients joining a network game, so everything that
 * the simulation uses must be saved here.
 */

#include "../stdafx.h"
#include "../saveload/saveload.h"
#include "../saveload/saveload_error.hpp"
#include "../direction_func.h"
#include "../map_func.h"
#include "rts_artillery.h"
#include "rts_base_gui.h"
#include "rts_building.h"
#include "rts_civilian.h"
#include "rts_combat.h"
#include "rts_cover.h"
#include "rts_effects.h"
#include "rts_ride.h"
#include "rts_sound.h"
#include "rts_town.h"
#include "rts_unit.h"
#include "rts_vehicle.h"
#include "rts_ways.h"

#include "../safeguards.h"

/**
 * Version of the RTS savegame data.
 *  - 0: no RTS data (savegame from before M1 or from vanilla OpenTTD).
 *  - 1: M1, squads and soldiers.
 *  - 2: squads walk in straight pieces: Squad::seg_x, Squad::seg_y, Squad::seg_done.
 *  - 3: M2, fighting: weapons, hit points, targets (new fields), damage of houses (RTSH chunk).
 *  - 4: cover: posts of soldiers, digging squads (new fields), trenches (RTST chunk).
 *  - 5: M3, civilians (RTSC chunk) and orders to shoot at civilians and houses (Squad::fire_civ, Squad::fire_tile).
 *  - 6: vehicles, carriers and wrecks (RTSW chunk); 16 bit hit points.
 *  - 7: military buildings (RTSB chunk), towns (RTSN chunk) and engineers, which changed the numbers of the weapons of vehicles.
 *  - 8: stocks of cargo in military buildings, and the cargo used by the units in training (new fields).
 *  - 9: squads riding on trains and road vehicles (new fields), measured times between stations (RTSL chunk).
 *  - 10: damaged and broken roads, tracks and bridges (RTSR chunk), charges (RTSX chunk), engineers who blow them up or repair them (new fields).
 *  - 11: guns (Soldier::deploy) and their shells in the air (RTSA chunk).
 *  - 12: armoured trains (new fields).
 */
static constexpr uint16_t RTS_SAVEGAME_VERSION = 12;

/** RTS savegame version of the game being loaded; 0 when it has no RTS data. Reset after loading. */
uint16_t _rts_savegame_version = 0;

/** Description of the RTSV chunk. */
static const SaveLoad _rts_version_desc[] = {
	SaveLoad::Variable<VarFileType::U16>("version", SLE_GLOBAL_ADDRESS(_rts_savegame_version)),
};

/** Description of a squad within the savegame. */
static const SaveLoad _squad_desc[] = {
	SaveLoad::Variable<VarFileType::U8>("owner", SLE_OBJECT_ADDRESS(Squad, owner)),
	SaveLoad::Variable<VarFileType::U8>("state", SLE_OBJECT_ADDRESS(Squad, state)),
	SaveLoad::Variable<VarFileType::U8>("facing", SLE_OBJECT_ADDRESS(Squad, facing)),
	SaveLoad::Variable<VarFileType::I32>("x", SLE_OBJECT_ADDRESS(Squad, x)),
	SaveLoad::Variable<VarFileType::I32>("y", SLE_OBJECT_ADDRESS(Squad, y)),
	SaveLoad::Variable<VarFileType::U32>("dest", SLE_OBJECT_ADDRESS(Squad, dest)),
	SaveLoad::Vector<VarFileType::U32>("path", SLE_OBJECT_ADDRESS(Squad, path)),
	SaveLoad::Variable<VarFileType::U16>("path_pos", SLE_OBJECT_ADDRESS(Squad, path_pos)),
	SaveLoad::Vector<VarFileType::U32>("soldiers", SLE_OBJECT_ADDRESS(Squad, soldiers)),
	SaveLoad::Variable<VarFileType::I32>("seg_x", SLE_OBJECT_ADDRESS(Squad, seg_x)),
	SaveLoad::Variable<VarFileType::I32>("seg_y", SLE_OBJECT_ADDRESS(Squad, seg_y)),
	SaveLoad::Variable<VarFileType::I32>("seg_done", SLE_OBJECT_ADDRESS(Squad, seg_done)),
	SaveLoad::Variable<VarFileType::U8>("weapon", SLE_OBJECT_ADDRESS(Squad, weapon)),
	SaveLoad::Variable<VarFileType::U16>("target", SLE_OBJECT_ADDRESS(Squad, target)),
	SaveLoad::Variable<VarFileType::U16>("enemy", SLE_OBJECT_ADDRESS(Squad, enemy)),
	SaveLoad::Variable<VarFileType::Bool>("need_posts", SLE_OBJECT_ADDRESS(Squad, need_posts)),
	SaveLoad::Vector<VarFileType::U32>("dig_tiles", SLE_OBJECT_ADDRESS(Squad, dig_tiles)),
	SaveLoad::Variable<VarFileType::U8>("dig_facing", SLE_OBJECT_ADDRESS(Squad, dig_facing)),
	SaveLoad::Variable<VarFileType::U16>("fire_civ", SLE_OBJECT_ADDRESS(Squad, fire_civ)),
	SaveLoad::Variable<VarFileType::U32>("fire_tile", SLE_OBJECT_ADDRESS(Squad, fire_tile)),
	SaveLoad::Variable<VarFileType::U8>("type", SLE_OBJECT_ADDRESS(Squad, type)),
	SaveLoad::Variable<VarFileType::U16>("carrier", SLE_OBJECT_ADDRESS(Squad, carrier)),
	SaveLoad::Variable<VarFileType::U16>("board", SLE_OBJECT_ADDRESS(Squad, board)),
	SaveLoad::Variable<VarFileType::U8>("board_wait", SLE_OBJECT_ADDRESS(Squad, board_wait)),
	SaveLoad::Variable<VarFileType::U8>("full_size", SLE_OBJECT_ADDRESS(Squad, full_size)),
	SaveLoad::Variable<VarFileType::U16>("town", SLE_OBJECT_ADDRESS(Squad, town)),
	SaveLoad::Variable<VarFileType::U16>("bunker", SLE_OBJECT_ADDRESS(Squad, bunker)),
	SaveLoad::Variable<VarFileType::U16>("enter", SLE_OBJECT_ADDRESS(Squad, enter)),
	SaveLoad::Variable<VarFileType::U16>("work", SLE_OBJECT_ADDRESS(Squad, work)),
	SaveLoad::Variable<VarFileType::U32>("way", SLE_OBJECT_ADDRESS(Squad, way)),
	SaveLoad::Variable<VarFileType::Bool>("way_repair", SLE_OBJECT_ADDRESS(Squad, way_repair)),
	SaveLoad::Variable<VarFileType::U16>("way_work", SLE_OBJECT_ADDRESS(Squad, way_work)),
	SaveLoad::Variable<VarFileType::U8>("ride_state", SLE_OBJECT_ADDRESS(Squad, ride_state)),
	SaveLoad::Variable<VarFileType::Bool>("seek_ride", SLE_OBJECT_ADDRESS(Squad, seek_ride)),
	SaveLoad::Variable<VarFileType::Bool>("ride_leave", SLE_OBJECT_ADDRESS(Squad, ride_leave)),
	SaveLoad::Variable<VarFileType::U8>("rides", SLE_OBJECT_ADDRESS(Squad, rides)),
	SaveLoad::Variable<VarFileType::U32>("ride_goal", SLE_OBJECT_ADDRESS(Squad, ride_goal)),
	SaveLoad::Variable<VarFileType::U16>("ride_from", SLE_OBJECT_ADDRESS(Squad, ride_from)),
	SaveLoad::Variable<VarFileType::U16>("ride_to", SLE_OBJECT_ADDRESS(Squad, ride_to)),
	SaveLoad::Variable<VarFileType::U8>("ride_type", SLE_OBJECT_ADDRESS(Squad, ride_type)),
	SaveLoad::Variable<VarFileType::U32>("ride_vehicle", SLE_OBJECT_ADDRESS(Squad, ride_vehicle)),
	SaveLoad::Variable<VarFileType::U16>("ride_wait", SLE_OBJECT_ADDRESS(Squad, ride_wait)),
	SaveLoad::Variable<VarFileType::U16>("ride_limit", SLE_OBJECT_ADDRESS(Squad, ride_limit)),
	SaveLoad::Vector<VarFileType::U8>("path_dirs", SLE_OBJECT_ADDRESS(Squad, path_dirs)),
	SaveLoad::Variable<VarFileType::Bool>("last_leg", SLE_OBJECT_ADDRESS(Squad, last_leg)),
	SaveLoad::Variable<VarFileType::U8>("train_legs", SLE_OBJECT_ADDRESS(Squad, train_legs)),
	SaveLoad::Variable<VarFileType::U16>("stalled", SLE_OBJECT_ADDRESS(Squad, stalled)),
};

/** Description of a soldier within the savegame. */
static const SaveLoad _soldier_desc[] = {
	SaveLoad::Variable<VarFileType::U16>("squad", SLE_OBJECT_ADDRESS(Soldier, squad)),
	SaveLoad::Variable<VarFileType::U8>("slot", SLE_OBJECT_ADDRESS(Soldier, slot)),
	SaveLoad::Variable<VarFileType::U8>("direction", SLE_OBJECT_ADDRESS(Soldier, direction)),
	SaveLoad::Variable<VarFileType::I32>("x", SLE_OBJECT_ADDRESS(Soldier, x)),
	SaveLoad::Variable<VarFileType::I32>("y", SLE_OBJECT_ADDRESS(Soldier, y)),
	SaveLoad::Variable<VarFileType::U16>("health", SLE_OBJECT_ADDRESS(Soldier, hp)),
	SaveLoad::Variable<VarFileType::U8>("burst_left", SLE_OBJECT_ADDRESS(Soldier, burst_left)),
	SaveLoad::Variable<VarFileType::U16>("cooldown", SLE_OBJECT_ADDRESS(Soldier, cooldown)),
	SaveLoad::Variable<VarFileType::U32>("target", SLE_OBJECT_ADDRESS(Soldier, target)),
	SaveLoad::Variable<VarFileType::Bool>("has_post", SLE_OBJECT_ADDRESS(Soldier, has_post)),
	SaveLoad::Variable<VarFileType::I32>("post_x", SLE_OBJECT_ADDRESS(Soldier, post_x)),
	SaveLoad::Variable<VarFileType::I32>("post_y", SLE_OBJECT_ADDRESS(Soldier, post_y)),
	SaveLoad::Variable<VarFileType::U8>("turret", SLE_OBJECT_ADDRESS(Soldier, turret)),
	SaveLoad::Variable<VarFileType::U8>("turn_wait", SLE_OBJECT_ADDRESS(Soldier, turn_wait)),
	SaveLoad::Variable<VarFileType::U8>("turret_wait", SLE_OBJECT_ADDRESS(Soldier, turret_wait)),
	SaveLoad::Variable<VarFileType::U8>("second_burst", SLE_OBJECT_ADDRESS(Soldier, second_burst)),
	SaveLoad::Variable<VarFileType::U16>("second_cooldown", SLE_OBJECT_ADDRESS(Soldier, second_cooldown)),
	SaveLoad::Variable<VarFileType::U16>("deploy", SLE_OBJECT_ADDRESS(Soldier, deploy)),
	SaveLoad::Variable<VarFileType::U32>("seat", SLE_OBJECT_ADDRESS(Soldier, seat)),
	SaveLoad::Variable<VarFileType::Bool>("seated", SLE_OBJECT_ADDRESS(Soldier, seated)),
	SaveLoad::Variable<VarFileType::U32>("car", SLE_OBJECT_ADDRESS(Soldier, car)),
	SaveLoad::Variable<VarFileType::U8>("type", SLE_OBJECT_ADDRESS(Soldier, type)),
};

/** Hit points of the soldier being loaded, from RTS data before version 6, which had 8 bit hit points. */
static uint8_t _soldier_old_hp;

/** Description of the fields of a soldier that only exist in older savegames. */
static const SaveLoad _soldier_old_desc[] = {
	SaveLoad::Variable<VarFileType::U8>("hp", SLE_GLOBAL_ADDRESS(_soldier_old_hp)),
};

/** Description of a wreck within the savegame. */
static const SaveLoad _wreck_desc[] = {
	SaveLoad::Variable<VarFileType::I32>("x", SLE_OBJECT_ADDRESS(RtsWreck, x)),
	SaveLoad::Variable<VarFileType::I32>("y", SLE_OBJECT_ADDRESS(RtsWreck, y)),
	SaveLoad::Variable<VarFileType::U8>("type", SLE_OBJECT_ADDRESS(RtsWreck, type)),
	SaveLoad::Variable<VarFileType::U8>("direction", SLE_OBJECT_ADDRESS(RtsWreck, direction)),
	SaveLoad::Variable<VarFileType::U16>("life", SLE_OBJECT_ADDRESS(RtsWreck, life)),
};

/** Description of a shell of the artillery within the savegame. */
static const SaveLoad _shell_desc[] = {
	SaveLoad::Variable<VarFileType::I32>("from_x", SLE_OBJECT_ADDRESS(RtsShell, from_x)),
	SaveLoad::Variable<VarFileType::I32>("from_y", SLE_OBJECT_ADDRESS(RtsShell, from_y)),
	SaveLoad::Variable<VarFileType::I32>("x", SLE_OBJECT_ADDRESS(RtsShell, x)),
	SaveLoad::Variable<VarFileType::I32>("y", SLE_OBJECT_ADDRESS(RtsShell, y)),
	SaveLoad::Variable<VarFileType::U16>("left", SLE_OBJECT_ADDRESS(RtsShell, left)),
	SaveLoad::Variable<VarFileType::U16>("flight", SLE_OBJECT_ADDRESS(RtsShell, flight)),
	SaveLoad::Variable<VarFileType::U8>("weapon", SLE_OBJECT_ADDRESS(RtsShell, weapon)),
	SaveLoad::Variable<VarFileType::U8>("owner", SLE_OBJECT_ADDRESS(RtsShell, owner)),
	SaveLoad::Variable<VarFileType::U32>("order", SLE_OBJECT_ADDRESS(RtsShell, order)),
};

/** Description of a civilian within the savegame. */
static const SaveLoad _civilian_desc[] = {
	SaveLoad::Variable<VarFileType::U16>("town", SLE_OBJECT_ADDRESS(Civilian, town)),
	SaveLoad::Variable<VarFileType::U8>("state", SLE_OBJECT_ADDRESS(Civilian, state)),
	SaveLoad::Variable<VarFileType::U8>("look", SLE_OBJECT_ADDRESS(Civilian, look)),
	SaveLoad::Variable<VarFileType::U8>("direction", SLE_OBJECT_ADDRESS(Civilian, direction)),
	SaveLoad::Variable<VarFileType::U8>("hp", SLE_OBJECT_ADDRESS(Civilian, hp)),
	SaveLoad::Variable<VarFileType::I8>("lane", SLE_OBJECT_ADDRESS(Civilian, lane)),
	SaveLoad::Variable<VarFileType::I32>("x", SLE_OBJECT_ADDRESS(Civilian, x)),
	SaveLoad::Variable<VarFileType::I32>("y", SLE_OBJECT_ADDRESS(Civilian, y)),
	SaveLoad::Variable<VarFileType::I32>("tx", SLE_OBJECT_ADDRESS(Civilian, tx)),
	SaveLoad::Variable<VarFileType::I32>("ty", SLE_OBJECT_ADDRESS(Civilian, ty)),
	SaveLoad::Variable<VarFileType::U32>("from", SLE_OBJECT_ADDRESS(Civilian, from)),
	SaveLoad::Variable<VarFileType::U32>("house", SLE_OBJECT_ADDRESS(Civilian, house)),
	SaveLoad::Variable<VarFileType::U16>("timer", SLE_OBJECT_ADDRESS(Civilian, timer)),
	SaveLoad::Variable<VarFileType::I32>("danger_x", SLE_OBJECT_ADDRESS(Civilian, danger_x)),
	SaveLoad::Variable<VarFileType::I32>("danger_y", SLE_OBJECT_ADDRESS(Civilian, danger_y)),
};

/** Description of the damage of a house within the savegame. */
static const SaveLoad _house_damage_desc[] = {
	SaveLoad::Variable<VarFileType::U32>("tile", SLE_OBJECT_ADDRESS(RtsHouseDamage, tile)),
	SaveLoad::Variable<VarFileType::U16>("house", SLE_OBJECT_ADDRESS(RtsHouseDamage, house)),
	SaveLoad::Variable<VarFileType::U16>("damage", SLE_OBJECT_ADDRESS(RtsHouseDamage, damage)),
};

/** Description of a trench within the savegame. */
static const SaveLoad _trench_desc[] = {
	SaveLoad::Variable<VarFileType::U32>("tile", SLE_OBJECT_ADDRESS(RtsTrench, tile)),
	SaveLoad::Variable<VarFileType::U16>("work", SLE_OBJECT_ADDRESS(RtsTrench, work)),
	SaveLoad::Variable<VarFileType::U8>("facing", SLE_OBJECT_ADDRESS(RtsTrench, facing)),
};

static std::vector<RtsHire> _order_hires; ///< The units of the queue that is being saved or loaded.
static std::vector<uint16_t> _order_price; ///< The cargo of these units that made them cheaper.
static std::vector<uint16_t> _order_speed; ///< The cargo of these units that made them faster.

/**
 * Split a queue into the lists that are written to the savegame.
 * @param queue The queue.
 */
static void RtsQueueToSave(const std::vector<RtsOrder> &queue)
{
	_order_hires.clear();
	_order_price.clear();
	_order_speed.clear();
	for (const RtsOrder &order : queue) {
		_order_hires.push_back(order.hire);
		_order_price.push_back(order.used[to_underlying(RtsStock::Price)]);
		_order_speed.push_back(order.used[to_underlying(RtsStock::Speed)]);
	}
}

/**
 * Put a queue together from the lists of the savegame.
 * @return The queue.
 */
static std::vector<RtsOrder> RtsQueueFromSave()
{
	std::vector<RtsOrder> queue;
	for (size_t i = 0; i < _order_hires.size(); i++) {
		RtsOrder order{ _order_hires[i] };
		if (i < _order_price.size()) order.used[to_underlying(RtsStock::Price)] = _order_price[i];
		if (i < _order_speed.size()) order.used[to_underlying(RtsStock::Speed)] = _order_speed[i];
		queue.push_back(order);
	}
	return queue;
}

/** Description of a military building within the savegame. Its owner is stored on the map. */
static const SaveLoad _building_desc[] = {
	SaveLoad::Variable<VarFileType::U8>("type", SLE_OBJECT_ADDRESS(RtsBuilding, type)),
	SaveLoad::Variable<VarFileType::U32>("tile", SLE_OBJECT_ADDRESS(RtsBuilding, tile)),
	SaveLoad::Variable<VarFileType::U16>("town", SLE_OBJECT_ADDRESS(RtsBuilding, town)),
	SaveLoad::Variable<VarFileType::U16>("work", SLE_OBJECT_ADDRESS(RtsBuilding, work)),
	SaveLoad::Variable<VarFileType::U16>("hp", SLE_OBJECT_ADDRESS(RtsBuilding, hp)),
	SaveLoad::Variable<VarFileType::U8>("repair", SLE_OBJECT_ADDRESS(RtsBuilding, repair)),
	SaveLoad::Vector<VarFileType::U8>("queue", SLE_GLOBAL_ADDRESS(_order_hires)),
	SaveLoad::Vector<VarFileType::U16>("queue_price", SLE_GLOBAL_ADDRESS(_order_price)),
	SaveLoad::Vector<VarFileType::U16>("queue_speed", SLE_GLOBAL_ADDRESS(_order_speed)),
	SaveLoad::Variable<VarFileType::U16>("stock_price", SLE_OBJECT_ADDRESS(RtsBuilding, stock[0])),
	SaveLoad::Variable<VarFileType::U16>("stock_speed", SLE_OBJECT_ADDRESS(RtsBuilding, stock[1])),
	SaveLoad::Variable<VarFileType::U16>("progress", SLE_OBJECT_ADDRESS(RtsBuilding, progress)),
	SaveLoad::Variable<VarFileType::U32>("rally", SLE_OBJECT_ADDRESS(RtsBuilding, rally)),
};

/** Description of the war state of a town within the savegame. */
static const SaveLoad _town_desc[] = {
	SaveLoad::Variable<VarFileType::U16>("town", SLE_OBJECT_ADDRESS(RtsTown, town)),
	SaveLoad::Variable<VarFileType::U8>("owner", SLE_OBJECT_ADDRESS(RtsTown, owner)),
	SaveLoad::Variable<VarFileType::U8>("captor", SLE_OBJECT_ADDRESS(RtsTown, captor)),
	SaveLoad::Variable<VarFileType::U16>("capture", SLE_OBJECT_ADDRESS(RtsTown, progress_capture)),
	SaveLoad::Variable<VarFileType::U8>("militia_wait", SLE_OBJECT_ADDRESS(RtsTown, militia_wait)),
	SaveLoad::Vector<VarFileType::U8>("queue", SLE_GLOBAL_ADDRESS(_order_hires)),
	SaveLoad::Variable<VarFileType::U16>("progress", SLE_OBJECT_ADDRESS(RtsTown, progress)),
	SaveLoad::Variable<VarFileType::U32>("rally", SLE_OBJECT_ADDRESS(RtsTown, rally)),
};

/** A measured leg as it is written to the savegame. */
struct RtsSavedLeg {
	RtsRideLegKey key; ///< The stations.
	RtsRideLeg leg; ///< The times.
};

/** Description of a measured leg between two stations within the savegame. */
static const SaveLoad _leg_desc[] = {
	SaveLoad::Variable<VarFileType::U16>("from", SLE_OBJECT_ADDRESS(RtsSavedLeg, key.from)),
	SaveLoad::Variable<VarFileType::U16>("to", SLE_OBJECT_ADDRESS(RtsSavedLeg, key.to)),
	SaveLoad::Variable<VarFileType::U8>("type", SLE_OBJECT_ADDRESS(RtsSavedLeg, key.type)),
	SaveLoad::Variable<VarFileType::U32>("travel", SLE_OBJECT_ADDRESS(RtsSavedLeg, leg.travel)),
	SaveLoad::Variable<VarFileType::U32>("stop", SLE_OBJECT_ADDRESS(RtsSavedLeg, leg.stop)),
};

/** Description of a damaged road, track or bridge within the savegame. */
static const SaveLoad _way_desc[] = {
	SaveLoad::Variable<VarFileType::U32>("tile", SLE_OBJECT_ADDRESS(RtsWay, tile)),
	SaveLoad::Variable<VarFileType::U16>("damage", SLE_OBJECT_ADDRESS(RtsWay, damage)),
	SaveLoad::Variable<VarFileType::U16>("work", SLE_OBJECT_ADDRESS(RtsWay, work)),
	SaveLoad::Variable<VarFileType::Bool>("broken", SLE_OBJECT_ADDRESS(RtsWay, broken)),
	SaveLoad::Variable<VarFileType::U8>("breaker", SLE_OBJECT_ADDRESS(RtsWay, breaker)),
	SaveLoad::Variable<VarFileType::Bool>("deliberate", SLE_OBJECT_ADDRESS(RtsWay, deliberate)),
};

/** Description of a charge within the savegame. */
static const SaveLoad _charge_desc[] = {
	SaveLoad::Variable<VarFileType::U32>("tile", SLE_OBJECT_ADDRESS(RtsCharge, tile)),
	SaveLoad::Variable<VarFileType::I32>("x", SLE_OBJECT_ADDRESS(RtsCharge, x)),
	SaveLoad::Variable<VarFileType::I32>("y", SLE_OBJECT_ADDRESS(RtsCharge, y)),
	SaveLoad::Variable<VarFileType::U16>("fuse", SLE_OBJECT_ADDRESS(RtsCharge, fuse)),
	SaveLoad::Variable<VarFileType::U8>("owner", SLE_OBJECT_ADDRESS(RtsCharge, owner)),
};

/** RTS savegame version. */
struct RTSVChunkHandler : ChunkHandler {
	RTSVChunkHandler() : ChunkHandler("RTSV", ChunkType::Table) {}

	void Save() const override
	{
		SlTableHeader(_rts_version_desc);
		_rts_savegame_version = RTS_SAVEGAME_VERSION;
		SlSetArrayIndex(0);
		SlGlobList(_rts_version_desc);
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_rts_version_desc);
		if (SlIterateArray() == -1) return;
		SlGlobList(slt);
		if (SlIterateArray() != -1) SlErrorCorrupt("Too many RTSV entries");
	}
};

/** Squads. */
struct RTSQChunkHandler : ChunkHandler {
	RTSQChunkHandler() : ChunkHandler("RTSQ", ChunkType::Table) {}

	void Save() const override
	{
		SlTableHeader(_squad_desc);
		for (Squad *sq : Squad::Iterate()) {
			SlSetArrayIndex(sq->index);
			SlObject(sq, _squad_desc);
		}
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_squad_desc);
		int index;
		while ((index = SlIterateArray()) != -1) {
			Squad *sq = Squad::CreateAtIndex(SquadID(index));
			SlObject(sq, slt);
		}
	}
};

/** Soldiers. */
struct RTSSChunkHandler : ChunkHandler {
	RTSSChunkHandler() : ChunkHandler("RTSS", ChunkType::Table) {}

	void Save() const override
	{
		SlTableHeader(_soldier_desc);
		for (Soldier *s : Soldier::Iterate()) {
			SlSetArrayIndex(s->index);
			SlObject(s, _soldier_desc);
		}
	}

	void Load() const override
	{
		/* Also accept the fields of older savegames. */
		std::vector<SaveLoad> known(std::begin(_soldier_desc), std::end(_soldier_desc));
		known.insert(known.end(), std::begin(_soldier_old_desc), std::end(_soldier_old_desc));
		const std::vector<SaveLoad> slt = SlTableHeader(known);
		int index;
		while ((index = SlIterateArray()) != -1) {
			Soldier *s = Soldier::CreateAtIndex(SoldierID(index));
			_soldier_old_hp = 0;
			SlObject(s, slt);
			if (_soldier_old_hp != 0) s->hp = _soldier_old_hp;
		}
	}
};

/** Civilians. */
struct RTSCChunkHandler : ChunkHandler {
	RTSCChunkHandler() : ChunkHandler("RTSC", ChunkType::Table) {}

	void Save() const override
	{
		SlTableHeader(_civilian_desc);
		for (Civilian *c : Civilian::Iterate()) {
			SlSetArrayIndex(c->index);
			SlObject(c, _civilian_desc);
		}
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_civilian_desc);
		int index;
		while ((index = SlIterateArray()) != -1) {
			Civilian *c = Civilian::CreateAtIndex(CivilianID(index));
			SlObject(c, slt);
		}
	}
};

/** Damage of houses. */
struct RTSHChunkHandler : ChunkHandler {
	RTSHChunkHandler() : ChunkHandler("RTSH", ChunkType::Table) {}

	void Save() const override
	{
		SlTableHeader(_house_damage_desc);
		int index = 0;
		for (auto &[tile, hd] : _rts_house_damage) {
			SlSetArrayIndex(index++);
			SlObject(&hd, _house_damage_desc);
		}
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_house_damage_desc);
		while (SlIterateArray() != -1) {
			RtsHouseDamage hd;
			SlObject(&hd, slt);
			_rts_house_damage[hd.tile] = hd;
		}
	}
};

/** Trenches. */
struct RTSTChunkHandler : ChunkHandler {
	RTSTChunkHandler() : ChunkHandler("RTST", ChunkType::Table) {}

	void Save() const override
	{
		SlTableHeader(_trench_desc);
		int index = 0;
		for (auto &[tile, t] : _rts_trenches) {
			SlSetArrayIndex(index++);
			SlObject(&t, _trench_desc);
		}
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_trench_desc);
		while (SlIterateArray() != -1) {
			RtsTrench t;
			SlObject(&t, slt);
			if (t.tile >= Map::Size()) continue;
			if (!IsValidDirection(t.facing)) t.facing = Direction::NE;
			_rts_trenches[t.tile] = t;
		}
	}
};

/** Wrecks of vehicles. */
struct RTSWChunkHandler : ChunkHandler {
	RTSWChunkHandler() : ChunkHandler("RTSW", ChunkType::Table) {}

	void Save() const override
	{
		SlTableHeader(_wreck_desc);
		int index = 0;
		for (RtsWreck &w : _rts_wrecks) {
			SlSetArrayIndex(index++);
			SlObject(&w, _wreck_desc);
		}
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_wreck_desc);
		while (SlIterateArray() != -1) {
			RtsWreck w;
			SlObject(&w, slt);
			if (w.type == RtsUnitType::Infantry || w.type >= RtsUnitType::End || !IsValidDirection(w.direction)) continue;
			_rts_wrecks.push_back(w);
		}
	}
};

/** Military buildings. */
struct RTSBChunkHandler : ChunkHandler {
	RTSBChunkHandler() : ChunkHandler("RTSB", ChunkType::Table) {}

	void Save() const override
	{
		SlTableHeader(_building_desc);
		for (RtsBuilding *b : RtsBuilding::Iterate()) {
			SlSetArrayIndex(b->index);
			RtsQueueToSave(b->queue);
			SlObject(b, _building_desc);
		}
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_building_desc);
		int index;
		while ((index = SlIterateArray()) != -1) {
			RtsBuilding *b = RtsBuilding::CreateAtIndex(RtsBuildingID(index));
			RtsQueueToSave({});
			SlObject(b, slt);
			b->queue = RtsQueueFromSave();
		}
	}
};

/** Towns in the war. */
struct RTSNChunkHandler : ChunkHandler {
	RTSNChunkHandler() : ChunkHandler("RTSN", ChunkType::Table) {}

	void Save() const override
	{
		SlTableHeader(_town_desc);
		int index = 0;
		for (auto &[town, t] : _rts_towns) {
			SlSetArrayIndex(index++);
			RtsQueueToSave(t.queue);
			SlObject(&t, _town_desc);
		}
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_town_desc);
		while (SlIterateArray() != -1) {
			RtsTown t;
			RtsQueueToSave({});
			SlObject(&t, slt);
			t.queue = RtsQueueFromSave();
			_rts_towns[t.town] = t;
		}
	}
};

/** Measured times between stations. */
struct RTSLChunkHandler : ChunkHandler {
	RTSLChunkHandler() : ChunkHandler("RTSL", ChunkType::Table) {}

	void Save() const override
	{
		SlTableHeader(_leg_desc);
		int index = 0;
		for (const auto &[key, leg] : _rts_ride_legs) {
			SlSetArrayIndex(index++);
			RtsSavedLeg saved{ key, leg };
			SlObject(&saved, _leg_desc);
		}
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_leg_desc);
		while (SlIterateArray() != -1) {
			RtsSavedLeg saved;
			SlObject(&saved, slt);
			_rts_ride_legs[saved.key] = saved.leg;
		}
	}
};

/** Damaged roads, tracks and bridges. */
struct RTSRChunkHandler : ChunkHandler {
	RTSRChunkHandler() : ChunkHandler("RTSR", ChunkType::Table) {}

	void Save() const override
	{
		SlTableHeader(_way_desc);
		int index = 0;
		for (auto &[tile, w] : _rts_ways) {
			SlSetArrayIndex(index++);
			SlObject(&w, _way_desc);
		}
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_way_desc);
		while (SlIterateArray() != -1) {
			RtsWay w;
			SlObject(&w, slt);
			_rts_ways[w.tile] = w;
		}
	}
};

/** Charges of engineers. */
struct RTSXChunkHandler : ChunkHandler {
	RTSXChunkHandler() : ChunkHandler("RTSX", ChunkType::Table) {}

	void Save() const override
	{
		SlTableHeader(_charge_desc);
		int index = 0;
		for (RtsCharge &c : _rts_charges) {
			SlSetArrayIndex(index++);
			SlObject(&c, _charge_desc);
		}
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_charge_desc);
		while (SlIterateArray() != -1) {
			RtsCharge c;
			SlObject(&c, slt);
			_rts_charges.push_back(c);
		}
	}
};

/** Shells of the artillery in the air. */
struct RTSAChunkHandler : ChunkHandler {
	RTSAChunkHandler() : ChunkHandler("RTSA", ChunkType::Table) {}

	void Save() const override
	{
		SlTableHeader(_shell_desc);
		int index = 0;
		for (RtsShell &shell : _rts_shells) {
			SlSetArrayIndex(index++);
			SlObject(&shell, _shell_desc);
		}
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_shell_desc);
		while (SlIterateArray() != -1) {
			RtsShell shell;
			SlObject(&shell, slt);
			_rts_shells.push_back(shell);
		}
	}
};

static const RTSVChunkHandler RTSV;
static const RTSQChunkHandler RTSQ;
static const RTSSChunkHandler RTSS;
static const RTSHChunkHandler RTSH;
static const RTSTChunkHandler RTST;
static const RTSCChunkHandler RTSC;
static const RTSWChunkHandler RTSW;
static const RTSBChunkHandler RTSB;
static const RTSNChunkHandler RTSN;
static const RTSLChunkHandler RTSL;
static const RTSRChunkHandler RTSR;
static const RTSXChunkHandler RTSX;
static const RTSAChunkHandler RTSA;
static const ChunkHandlerRef rts_chunk_handlers[] = {
	RTSV,
	RTSQ,
	RTSS,
	RTSH,
	RTST,
	RTSC,
	RTSW,
	RTSB,
	RTSN,
	RTSL,
	RTSR,
	RTSX,
	RTSA,
};

/**
 * Clears the state of the fork that is not kept in pools, together with the pools:
 * when a new game starts and before a game is loaded.
 */
struct RtsStateCleaner : PoolBase {
	RtsStateCleaner() : PoolBase(PoolType::Normal) {}

	void CleanPool() override
	{
		_rts_house_damage.clear();
		_rts_trenches.clear();
		_rts_wrecks.clear();
		_rts_shells.clear();
		_rts_towns.clear();
		_rts_ride_legs.clear();
		RtsClearWays();
		RtsClearBuildMenu();
		RtsClearEffects();
		RtsClearSounds();
	}
};

/** The one cleaner, registered with the pools. */
static RtsStateCleaner _rts_state_cleaner;

extern const ChunkHandlerTable _rts_chunk_handlers(rts_chunk_handlers);
