/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_building.cpp Military buildings: construction, damage, hiring of units, depots, pillboxes.
 *
 * Everything here runs in the game loop on every client: integer maths only, and pools and
 * maps are always processed in the same order.
 */

#include "../stdafx.h"
#include "../clear_map.h"
#include "../command_func.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../core/backup_type.hpp"
#include "../core/pool_func.hpp"
#include "../core/random_func.hpp"
#include "../debug.h"
#include "../landscape.h"
#include "../bridge_map.h"
#include "../cargotype.h"
#include "../landscape_cmd.h"
#include "../map_func.h"
#include "../news_func.h"
#include "../object_base.h"
#include "../object_map.h"
#include "../settings_type.h"
#include "../station_base.h"
#include "../strings_func.h"
#include "../town.h"
#include "../viewport_func.h"
#include "../window_func.h"
#include "../timer/timer_game_calendar.h"
#include "../timer/timer_game_tick.h"
#include "rts_building.h"
#include "rts_combat.h"
#include "rts_cover.h"
#include "rts_effects.h"
#include "rts_gui.h"
#include "rts_pathfind.h"
#include "rts_sound.h"
#include "rts_town.h"
#include "rts_train.h"
#include "rts_unit.h"
#include "rts_vehicle.h"
#include "rts_ways.h"

#include "table/strings.h"

#include "../safeguards.h"

RtsBuildingPool _rts_building_pool("RtsBuilding");
INSTANTIATE_POOL_METHODS(RtsBuilding)

/** Game ticks in a second. */
static constexpr uint16_t SECOND = 37;

/** The buildings, in the order of #RtsBuildingType. A brigade has 4 engineers. */
static const RtsBuildingInfo _rts_buildings[] = {
	/* name        string                     cost   size height work             hp    armour near_town */
	{ "barracks", STR_RTS_BUILDING_BARRACKS, 20000, 2,   18,    4 * 40 * SECOND, 2000, 9,     true },
	{ "workshop", STR_RTS_BUILDING_WORKSHOP, 40000, 2,   22,    4 * 60 * SECOND, 2600, 9,     true },
	{ "depot",    STR_RTS_BUILDING_DEPOT,    10000, 1,   12,    4 * 20 * SECOND, 900,  8,     false },
	{ "pillbox",  STR_RTS_BUILDING_PILLBOX,  8000,  1,   10,    4 * 30 * SECOND, 1400, 40,    false },
};
static_assert(std::size(_rts_buildings) == to_underlying(RtsBuildingType::End));

/** The units for hire, in the order of #RtsHire. */
static const RtsHireInfo _rts_hires[] = {
	/* name        string                  cost   ticks        type                      weapon                 soldiers              cargo */
	{ "rifle",    STR_RTS_HIRE_RIFLES,     5000,  15 * SECOND, RtsUnitType::Infantry,    RtsWeapon::Rifle,      RTS_DEFAULT_SQUAD_SIZE,{ 20, 10 } },
	{ "smg",      STR_RTS_HIRE_SMGS,       5000,  15 * SECOND, RtsUnitType::Infantry,    RtsWeapon::Smg,        RTS_DEFAULT_SQUAD_SIZE,{ 20, 10 } },
	{ "mg",       STR_RTS_HIRE_MGS,        8000,  20 * SECOND, RtsUnitType::Infantry,    RtsWeapon::MachineGun, RTS_DEFAULT_SQUAD_SIZE,{ 32, 16 } },
	{ "at",       STR_RTS_HIRE_LAUNCHERS,  10000, 25 * SECOND, RtsUnitType::Infantry,    RtsWeapon::Launcher,   RTS_DEFAULT_SQUAD_SIZE,{ 40, 20 } },
	{ "engineer", STR_RTS_HIRE_ENGINEERS,  4000,  10 * SECOND, RtsUnitType::Infantry,    RtsWeapon::Engineer,   4,                     { 0, 0 } },
	{ "tank",     STR_RTS_HIRE_TANK,       30000, 45 * SECOND, RtsUnitType::Tank,        RtsWeapon::TankGun,    1,                     { 60, 30 } },
	{ "car",      STR_RTS_HIRE_CAR,        12000, 25 * SECOND, RtsUnitType::ArmouredCar, RtsWeapon::VehicleMg,  1,                     { 24, 12 } },
	{ "apc",      STR_RTS_HIRE_APC,        15000, 30 * SECOND, RtsUnitType::Apc,         RtsWeapon::VehicleMg,  1,                     { 30, 15 } },
	{ "gun",      STR_RTS_HIRE_GUN,        10000, 30 * SECOND, RtsUnitType::FieldGun,    RtsWeapon::FieldHowitzer, 1,                  { 20, 10 } },
	{ "spg",      STR_RTS_HIRE_SPG,        40000, 55 * SECOND, RtsUnitType::SelfPropelledGun, RtsWeapon::SelfPropelledHowitzer, 1,     { 80, 40 } },
};
static_assert(std::size(_rts_hires) == to_underlying(RtsHire::End));

/** Cargo that is of use in a military building. */
struct RtsStockCargo {
	RtsBuildingType building; ///< The building.
	CargoLabel cargo; ///< The cargo.
	RtsStock stock; ///< What it is good for.
};

/** All cargo that is of use in military buildings. The texts of the building window name them too. */
static const RtsStockCargo _rts_stock_cargoes[] = {
	{ RtsBuildingType::Barracks, CT_PASSENGERS, RtsStock::Price },
	{ RtsBuildingType::Barracks, CT_GOODS, RtsStock::Speed },
	{ RtsBuildingType::Workshop, CT_STEEL, RtsStock::Price },
	{ RtsBuildingType::Workshop, CT_OIL, RtsStock::Speed },
	{ RtsBuildingType::Workshop, CT_GOODS, RtsStock::Speed },
};

/** Hit points of a building whose construction just started, in percent. */
static constexpr uint RTS_SITE_HP_PERCENT = 10;
/** Engineer ticks to repair one hit point. */
static constexpr uint8_t RTS_REPAIR_WORK = 4;
/** Idle engineers look this often (in ticks) for a building to work on. */
static constexpr uint RTS_WORK_THINK_INTERVAL = 64;
/** Idle engineers help at buildings this close by themselves (RTS units, 8 tiles). */
static constexpr int RTS_WORK_HELP_DISTANCE = 8 * RTS_TILE_UNITS;
/** Engineers that could not reach their building try again this often (in ticks). */
static constexpr uint RTS_WORK_RETRY_INTERVAL = 256;
/** Squads this close to a depot, and vehicles this close to a workshop, are looked after (RTS units, 5 tiles). */
static constexpr int RTS_SERVICE_DISTANCE = 5 * RTS_TILE_UNITS;
/** A depot heals one hit point of every soldier this often (in ticks): 100 in half a minute. */
static constexpr uint RTS_HEAL_INTERVAL = 11;
/** A workshop repairs one hit point of every vehicle this often (in ticks): a tank in about a minute. */
static constexpr uint RTS_VEHICLE_REPAIR_INTERVAL = 4;
/** A depot sends out one new soldier this often (in ticks): every 8 seconds. */
static constexpr uint RTS_REFILL_INTERVAL = 8 * SECOND;
/** Distance of engineers from the wall they work on (RTS units, 2.5 world pixels). */
static constexpr int RTS_WORK_SPOT_DISTANCE = 40;
/** A squad next to its pillbox gets in after this many ticks, even when a soldier cannot get closer. */
static constexpr uint8_t RTS_ENTER_PATIENCE = 250;
/** Least damage of the soldiers in a pillbox that collapses. */
static constexpr uint RTS_COLLAPSE_DAMAGE_MIN = 20;
/** Most damage of the soldiers in a pillbox that collapses: they may die. */
static constexpr uint RTS_COLLAPSE_DAMAGE_MAX = 130;

/**
 * Get the properties of a kind of building.
 * @param type The kind.
 * @return The properties.
 */
const RtsBuildingInfo &RtsGetBuildingInfo(RtsBuildingType type)
{
	return _rts_buildings[type < RtsBuildingType::End ? to_underlying(type) : 0];
}

/**
 * Get the properties of a unit for hire.
 * @param hire The unit.
 * @return The properties.
 */
const RtsHireInfo &RtsGetHireInfo(RtsHire hire)
{
	return _rts_hires[hire < RtsHire::End ? to_underlying(hire) : 0];
}

/**
 * Get the properties of the unit for hire that a squad or vehicle is, however it came into the game.
 * @param sq The squad or vehicle.
 * @return The properties.
 */
const RtsHireInfo &RtsGetHireInfo(const Squad *sq)
{
	for (const RtsHireInfo &hi : _rts_hires) {
		if (hi.type == sq->type && (sq->IsVehicle() || hi.weapon == sq->weapon)) return hi;
	}
	NOT_REACHED();
}

/**
 * Money that a squad or vehicle costs its owner once a minute: a part of the price, for the soldiers that are left.
 * @param sq The squad or vehicle.
 * @return The money.
 */
Money RtsGetUpkeep(const Squad *sq)
{
	if (sq->type == RtsUnitType::Train) return static_cast<int64_t>(RtsGetTrainPrice(sq)) * RTS_UPKEEP_PERCENT / 100;
	const RtsHireInfo &hi = RtsGetHireInfo(sq);
	return hi.cost * static_cast<int64_t>(sq->soldiers.size()) * RTS_UPKEEP_PERCENT / (hi.soldiers * 100);
}

/**
 * Find a kind of building by its name in console commands.
 * @param name The name.
 * @return The kind, or std::nullopt.
 */
std::optional<RtsBuildingType> RtsParseBuilding(std::string_view name)
{
	for (uint i = 0; i < std::size(_rts_buildings); i++) {
		if (name == _rts_buildings[i].name) return static_cast<RtsBuildingType>(i);
	}
	return std::nullopt;
}

/**
 * Find a unit for hire by its name in console commands.
 * @param name The name.
 * @return The unit, or std::nullopt.
 */
std::optional<RtsHire> RtsParseHire(std::string_view name)
{
	for (uint i = 0; i < std::size(_rts_hires); i++) {
		if (name == _rts_hires[i].name) return static_cast<RtsHire>(i);
	}
	return std::nullopt;
}

/**
 * Which units can be hired in a kind of building?
 * @param type The kind of building.
 * @return The units, empty when it does not hire.
 */
std::span<const RtsHire> RtsGetHireOptions(RtsBuildingType type)
{
	static const RtsHire barracks[] = { RtsHire::Rifles, RtsHire::Smgs, RtsHire::MachineGuns, RtsHire::Launchers };
	static const RtsHire workshop[] = { RtsHire::Tank, RtsHire::ArmouredCar, RtsHire::Apc, RtsHire::FieldGun, RtsHire::SelfPropelledGun };
	switch (type) {
		case RtsBuildingType::Barracks: return barracks;
		case RtsBuildingType::Workshop: return workshop;
		default: return {};
	}
}

/**
 * Which units can be hired in a town?
 * @return The units.
 */
std::span<const RtsHire> RtsGetTownHireOptions()
{
	static const RtsHire town[] = { RtsHire::Engineers };
	return town;
}

/* ---------------------------------------------------------------------------------------------- */
/* Hiring                                                                                           */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Tiles around an area, starting at the southern side, where new units are not hidden behind the building.
 * @param area The area.
 * @return The tiles.
 */
static std::vector<TileIndex> RtsTilesAround(const TileArea &area)
{
	std::vector<TileIndex> tiles;
	const int x0 = static_cast<int>(TileX(area.tile)) - 1;
	const int y0 = static_cast<int>(TileY(area.tile)) - 1;
	const int x1 = x0 + area.w + 1;
	const int y1 = y0 + area.h + 1;
	auto add = [&tiles](int x, int y) {
		if (x >= 0 && y >= 0 && x <= static_cast<int>(Map::MaxX()) && y <= static_cast<int>(Map::MaxY())) tiles.push_back(TileXY(x, y));
	};
	for (int y = y1 - 1; y > y0; y--) add(x1, y);
	for (int x = x1 - 1; x > x0; x--) add(x, y1);
	add(x1, y1);
	add(x1, y0);
	add(x0, y1);
	for (int y = y1 - 1; y > y0; y--) add(x0, y);
	for (int x = x1 - 1; x > x0; x--) add(x, y0);
	add(x0, y0);
	return tiles;
}

/**
 * The walkable tile next to an area that is closest to another tile.
 * @param area The area.
 * @param from The other tile.
 * @return The tile, or INVALID_TILE when there is no way to the area.
 */
TileIndex RtsNearestTileAround(const TileArea &area, TileIndex from)
{
	TileIndex best = INVALID_TILE;
	uint best_dist = UINT_MAX;
	for (TileIndex tile : RtsTilesAround(area)) {
		if (!RtsIsTileWalkable(tile)) continue;
		const uint dist = DistanceSquare(tile, from);
		if (dist < best_dist) {
			best = tile;
			best_dist = dist;
		}
	}
	return best;
}

/**
 * Where a new unit appears: next to the area, if possible where nobody stands.
 * @param area The building, or the centre of the town.
 * @return The tile, or INVALID_TILE when everything around is blocked.
 */
static TileIndex RtsFindExitTile(const TileArea &area)
{
	TileIndex fallback = INVALID_TILE;
	for (TileIndex tile : RtsTilesAround(area)) {
		if (!RtsIsTileWalkable(tile)) continue;
		if (fallback == INVALID_TILE) fallback = tile;
		bool free = true;
		for (const Squad *sq : Squad::Iterate()) {
			if (!sq->IsInside() && sq->GetTile() == tile) {
				free = false;
				break;
			}
		}
		if (free) return tile;
	}
	return fallback;
}

/** @return The price that was paid: up to half off for the cargo that was used. */
Money RtsOrder::GetCost() const
{
	const RtsHireInfo &hi = RtsGetHireInfo(this->hire);
	const uint need = hi.cargo[to_underlying(RtsStock::Price)];
	return need == 0 ? hi.cost : hi.cost - hi.cost * this->used[to_underlying(RtsStock::Price)] / (need * 2);
}

/** @return The ticks to train the unit: up to twice as fast for the cargo that was used. */
uint RtsOrder::GetTicks() const
{
	const RtsHireInfo &hi = RtsGetHireInfo(this->hire);
	const uint need = hi.cargo[to_underlying(RtsStock::Speed)];
	return need == 0 ? hi.ticks : hi.ticks * need / (need + this->used[to_underlying(RtsStock::Speed)]);
}

/**
 * Get the order for a unit with as much help of the stock as there is now.
 * @param hire The unit.
 * @return The order.
 */
RtsOrder RtsProduction::MakeOrder(RtsHire hire) const
{
	RtsOrder order{ hire };
	for (size_t i = 0; i < order.used.size(); i++) order.used[i] = std::min(this->stock[i], RtsGetHireInfo(hire).cargo[i]);
	return order;
}

/**
 * Put an order at the end of the queue, and take its cargo from the stock.
 * @param order The order from #MakeOrder.
 */
void RtsProduction::AddOrder(const RtsOrder &order)
{
	for (size_t i = 0; i < order.used.size(); i++) this->stock[i] -= order.used[i];
	this->queue.push_back(order);
}

/**
 * Remove an order from the queue. Its cargo goes back to the stock, as far as there is room.
 * @param position Position in the queue.
 */
void RtsProduction::CancelOrder(size_t position)
{
	const RtsOrder &order = this->queue[position];
	for (size_t i = 0; i < order.used.size(); i++) this->stock[i] = std::min<uint>(this->stock[i] + order.used[i], RTS_STOCK_MAX[i]);
	this->queue.erase(this->queue.begin() + position);
	if (position == 0) this->progress = 0;
}

/**
 * Train the first unit of the queue for one tick. When it is ready it appears next to the building and walks to the rally point.
 * @param owner The company that hires.
 * @param area The building, or the centre of the town.
 * @return \c true if a unit was finished.
 */
bool RtsProduction::Tick(Owner owner, const TileArea &area)
{
	if (this->queue.empty()) return false;

	const RtsOrder &order = this->queue.front();
	const RtsHireInfo &hi = RtsGetHireInfo(order.hire);
	const uint ticks = order.GetTicks();
	if (this->progress < ticks) this->progress++;
	if (this->progress < ticks) return false;

	if (!Squad::CanAllocateItem() || !Soldier::CanAllocateItem(hi.soldiers)) return false;
	/* Not on every tick while the exit is blocked. */
	if (TimerGameTick::counter % 8 != 0) return false;
	const TileIndex exit = RtsFindExitTile(area);
	if (exit == INVALID_TILE) return false;

	Squad *sq = hi.type == RtsUnitType::Infantry ? RtsCreateSquad(owner, exit, hi.weapon, hi.soldiers) : RtsCreateVehicle(owner, exit, hi.type);
	if (this->rally != INVALID_TILE) sq->GoTo(this->rally);
	Debug(Facility::Misc, Severity::Debug1, "[rts] tick {}: company {} got {} as squad {} at {}x{}", TimerGameTick::counter, owner, hi.name, sq->index, TileX(exit), TileY(exit));

	this->queue.erase(this->queue.begin());
	this->progress = 0;
	return true;
}

/**
 * Give the money for all waiting units back, and forget them. Their cargo goes back to the stock.
 * @param owner The company that paid.
 */
void RtsProduction::Refund(Owner owner)
{
	Money sum = 0;
	for (const RtsOrder &order : this->queue) sum += order.GetCost();
	if (sum != 0) SubtractMoneyFromCompany(owner, CommandCost(ExpensesType::NewVehicles, -sum));
	while (!this->queue.empty()) this->CancelOrder(this->queue.size() - 1);
	this->rally = INVALID_TILE;
}

/**
 * Mix the hiring into the network checksum.
 * @param hash The checksum so far.
 * @return The new checksum.
 */
uint32_t RtsProduction::Checksum(uint32_t hash) const
{
	hash = RtsMixChecksum(hash, static_cast<uint32_t>(this->queue.size()));
	for (const RtsOrder &order : this->queue) {
		hash = RtsMixChecksum(hash, to_underlying(order.hire));
		for (uint16_t amount : order.used) hash = RtsMixChecksum(hash, amount);
	}
	for (uint16_t amount : this->stock) hash = RtsMixChecksum(hash, amount);
	hash = RtsMixChecksum(hash, this->progress);
	return RtsMixChecksum(hash, this->rally.base());
}

/* ---------------------------------------------------------------------------------------------- */
/* Buildings on the map                                                                             */
/* ---------------------------------------------------------------------------------------------- */

RtsBuilding::~RtsBuilding()
{
	if (CleaningPool()) return;

	for (Squad *sq : Squad::Iterate()) {
		if (sq->bunker == this->index) sq->LeaveBunker();
		if (sq->enter == this->index) sq->enter = RtsBuildingID::Invalid();
		if (sq->work == this->index) sq->work = RtsBuildingID::Invalid();
	}
	CloseWindowById(WindowClass::RtsBuilding, this->index);
	this->MarkDirty();
}

/** @return The owner of the building. */
Owner RtsBuilding::GetOwner() const
{
	return GetTileOwner(this->tile);
}

/** @return The tiles of the building. */
TileArea RtsBuilding::GetArea() const
{
	const uint8_t size = this->GetInfo().size;
	return TileArea(this->tile, size, size);
}

/** @return The middle of the building in RTS units. */
Point RtsBuilding::GetCentre() const
{
	const int half = this->GetInfo().size * RTS_TILE_UNITS / 2;
	return { static_cast<int>(TileX(this->tile)) * RTS_TILE_UNITS + half, static_cast<int>(TileY(this->tile)) * RTS_TILE_UNITS + half };
}

/**
 * Squared distance of a point from the walls.
 * @param x X of the point in RTS units.
 * @param y Y of the point in RTS units.
 * @return The squared distance, 0 inside the building.
 */
int64_t RtsBuilding::GetDistanceSquared(int32_t x, int32_t y) const
{
	const int32_t x0 = TileX(this->tile) * RTS_TILE_UNITS;
	const int32_t y0 = TileY(this->tile) * RTS_TILE_UNITS;
	const int32_t size = this->GetInfo().size * RTS_TILE_UNITS;
	return RtsDistanceSquared(x, y, Clamp(x, x0, x0 + size), Clamp(y, y0, y0 + size));
}

/**
 * Where an engineer stands while he works: along the wall closest to his squad.
 * @param x X of the squad in RTS units.
 * @param y Y of the squad in RTS units.
 * @param slot The engineer's place in the formation.
 * @param count Number of engineers.
 * @return The place in RTS units.
 */
Point RtsBuilding::GetWorkSpot(int32_t x, int32_t y, uint slot, uint count) const
{
	const int32_t x0 = TileX(this->tile) * RTS_TILE_UNITS;
	const int32_t y0 = TileY(this->tile) * RTS_TILE_UNITS;
	const int32_t size = this->GetInfo().size * RTS_TILE_UNITS;
	const int32_t dx = std::max({ x0 - x, x - x0 - size, 0 });
	const int32_t dy = std::max({ y0 - y, y - y0 - size, 0 });
	const int32_t along = size * (2 * static_cast<int32_t>(slot) + 1) / (2 * static_cast<int32_t>(std::max(count, 1U)));
	if (dx >= dy) return { x < x0 ? x0 - RTS_WORK_SPOT_DISTANCE : x0 + size + RTS_WORK_SPOT_DISTANCE, y0 + along };
	return { x0 + along, y < y0 ? y0 - RTS_WORK_SPOT_DISTANCE : y0 + size + RTS_WORK_SPOT_DISTANCE };
}

/** An engineer works on the building for one tick: he builds it, or repairs it when it is finished. */
void RtsBuilding::AddWork()
{
	const RtsBuildingInfo &bi = this->GetInfo();
	/* It collapses in this tick. */
	if (this->hp == 0) return;

	if (!this->IsFinished()) {
		/* The hit points grow with the building; damage taken on the way stays. */
		auto hp_at = [&bi](uint work) { return bi.hp * (RTS_SITE_HP_PERCENT + (100 - RTS_SITE_HP_PERCENT) * work / bi.work) / 100; };
		const uint grown = hp_at(this->work + 1) - hp_at(this->work);
		this->work++;
		this->hp = static_cast<uint16_t>(std::min<uint>(bi.hp, this->hp + grown));
		if (this->IsFinished()) {
			this->MarkDirty();
			SetWindowClassesDirty(WindowClass::RtsBuilding);
			Debug(Facility::Misc, Severity::Debug1, "[rts] tick {}: {} {} is finished", TimerGameTick::counter, bi.name, this->index);
		} else if (this->work % 32 == 0) {
			this->MarkDirty();
		}
		return;
	}

	if (this->hp >= bi.hp) return;
	if (++this->repair < RTS_REPAIR_WORK) return;
	this->repair = 0;
	this->hp++;
	if (this->hp % 16 == 0 || this->hp == bi.hp) this->MarkDirty();
}

/** Redraw the building on all viewports. */
void RtsBuilding::MarkDirty() const
{
	if (this->tile >= Map::Size()) return;
	constexpr int zb = static_cast<int>(ZOOM_BASE);
	const RtsBuildingInfo &bi = this->GetInfo();
	const Point pt = RemapCoords(TileX(this->tile) * TILE_SIZE, TileY(this->tile) * TILE_SIZE, GetTileMaxPixelZ(this->tile));
	const int half = bi.size * 2 * static_cast<int>(TILE_SIZE) + 4;
	/* Room above for the health bar and the marks of the garrison. */
	MarkAllViewportsDirty(pt.x - half * zb, pt.y - (bi.height + 16) * zb, pt.x + half * zb, pt.y + (half + 8) * zb);
}

/**
 * Get the military building on a tile.
 * @param tile The tile.
 * @return The building, or \c nullptr.
 */
RtsBuilding *RtsGetBuildingAt(TileIndex tile)
{
	if (tile >= Map::Size() || !IsTileType(tile, TileType::Object) || !IsObjectType(tile, OBJECT_RTS_BUILDING)) return nullptr;
	const TileIndex north = Object::GetByTile(tile)->location.tile;
	for (RtsBuilding *b : RtsBuilding::Iterate()) {
		if (b->tile == north) return b;
	}
	return nullptr;
}

/**
 * Put a construction site on the map. The tiles must be free and buildable.
 * @param type The kind of building.
 * @param tile The northern tile.
 * @param owner The owner.
 * @param town The town it belongs to, or TownID::Invalid().
 * @return The new building.
 */
RtsBuilding *RtsPlaceBuilding(RtsBuildingType type, TileIndex tile, Owner owner, TownID town)
{
	RtsBuilding *b = RtsBuilding::Create(type, tile, town);
	const TileArea area = b->GetArea();

	Object *o = Object::Create(OBJECT_RTS_BUILDING, CalcClosestTownFromTile(tile), area, TimerGameCalendar::date, static_cast<uint8_t>(0));
	for (TileIndex t : area) {
		_rts_trenches.erase(t);
		MakeObject(t, owner, o->index, WaterClass::Invalid, 0);
		MarkTileDirtyByTile(t);
	}
	Object::IncTypeCount(OBJECT_RTS_BUILDING);

	b->hp = static_cast<uint16_t>(std::max<uint>(1, b->GetInfo().hp * RTS_SITE_HP_PERCENT / 100));
	b->MarkDirty();

	/* Squads that stood here step aside. */
	for (Squad *sq : Squad::Iterate()) {
		if (sq->IsInside() || sq->IsInBunker()) continue;
		if (area.Contains(sq->GetTile()) && sq->state == SquadState::Idle) {
			const TileIndex free_tile = RtsNearestTileAround(area, sq->GetTile());
			if (free_tile != INVALID_TILE) sq->GoTo(free_tile);
		} else if (DistanceMax(sq->GetTile(), tile) <= 4) {
			sq->need_posts = true;
		}
	}
	return b;
}

/**
 * The object of a building is removed from the map, whatever the reason: forget the building. The garrison walks out.
 * @param tile The northern tile.
 */
void RtsOnBuildingCleared(TileIndex tile)
{
	for (RtsBuilding *b : RtsBuilding::Iterate()) {
		if (b->tile == tile) {
			delete b;
			return;
		}
	}
}

/**
 * Name of the building on a tile, for the land information window.
 * @param tile The tile.
 * @return The name.
 */
StringID RtsGetBuildingName(TileIndex tile)
{
	const RtsBuilding *b = RtsGetBuildingAt(tile);
	return b == nullptr ? STR_EMPTY : b->GetInfo().string;
}

/**
 * A bullet, shell or rocket hits a building.
 * @param tile Any tile. Nothing happens when there is no military building on it.
 * @param damage Damage of the hit.
 * @param penetration How thick walls the weapon can pierce.
 */
void RtsDamageBuilding(TileIndex tile, uint damage, uint penetration)
{
	RtsBuilding *b = RtsGetBuildingAt(tile);
	if (b == nullptr || b->hp == 0) return;
	const RtsBuildingInfo &bi = b->GetInfo();
	/* The walls of a construction site are not there yet. */
	const uint armour = b->IsFinished() ? bi.armour : bi.armour / 2;
	if (penetration <= armour) return;

	const uint loss = std::max<uint>(1, (damage * (penetration - armour) + penetration / 2) / penetration);
	b->hp = static_cast<uint16_t>(b->hp > loss ? b->hp - loss : 0);
	b->MarkDirty();
}

/**
 * Can a squad damage a building with its weapon?
 * @param sq The squad.
 * @param b The building.
 * @return \c true if it can.
 */
bool RtsCanHurtBuilding(const Squad *sq, const RtsBuilding *b)
{
	const uint armour = b->IsFinished() ? b->GetInfo().armour : b->GetInfo().armour / 2;
	return RtsGetWeaponInfo(sq->weapon).penetration > armour;
}

/**
 * A building was shot to pieces: the soldiers inside are hurt, and rubble stays.
 * @param b The building. Deleted.
 */
static void RtsCollapseBuilding(RtsBuilding *b)
{
	const TileArea area = b->GetArea();
	const Owner owner = b->GetOwner();
	Debug(Facility::Misc, Severity::Debug1, "[rts] tick {}: {} {} of {} collapses", TimerGameTick::counter, b->GetInfo().name, b->index, owner);

	Squad *garrison = RtsGetGarrison(b);
	if (garrison != nullptr) {
		for (SoldierID id : garrison->soldiers) {
			Soldier *s = Soldier::Get(id);
			const uint loss = RTS_COLLAPSE_DAMAGE_MIN + RandomRange(RTS_COLLAPSE_DAMAGE_MAX - RTS_COLLAPSE_DAMAGE_MIN + 1);
			s->hp = static_cast<uint16_t>(s->hp > loss ? s->hp - loss : 0);
		}
	}
	if (owner == _local_company) AddTileNewsItem(GetEncodedString(STR_NEWS_RTS_BUILDING_DESTROYED, b->GetInfo().string), NewsType::Accident, b->tile);

	/* Removing the object also deletes the building, see RtsOnBuildingCleared(). Water may remove anything. */
	AutoRestoreBackup cur_company(_current_company, OWNER_WATER);
	Command<Commands::LandscapeClear>::Do(DoCommandFlag::Execute, area.tile);

	for (TileIndex ruin : area) {
		if (!IsTileType(ruin, TileType::Clear)) continue;
		SetClearGroundDensity(ruin, ClearGround::Rough, 3);
		MarkTileDirtyByTile(ruin);
		RtsAddCollapse(ruin);
	}
	RtsPlaySound(RtsSound::Collapse, TileX(area.tile) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2, TileY(area.tile) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2, owner == _local_company);
}

/**
 * The barracks and workshops of a town go to its new owner. Units in training are lost, the old owner gets the money back.
 * @param town The town.
 * @param old_owner The old owner.
 * @param new_owner The new owner.
 */
void RtsCaptureBuildings(TownID town, Owner old_owner, Owner new_owner)
{
	for (RtsBuilding *b : RtsBuilding::Iterate()) {
		if (b->town != town || b->GetOwner() != old_owner) continue;
		b->Refund(old_owner);
		for (TileIndex tile : b->GetArea()) SetTileOwner(tile, new_owner);
		b->MarkDirty();
	}
	SetWindowClassesDirty(WindowClass::RtsBuilding);
}

/* ---------------------------------------------------------------------------------------------- */
/* Delivered cargo                                                                                  */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Does cargo help this kind of building?
 * @param type The kind.
 * @return \c true if it has a stock.
 */
bool RtsUsesStock(RtsBuildingType type)
{
	return std::ranges::any_of(_rts_stock_cargoes, [type](const RtsStockCargo &sc) { return sc.building == type; });
}

/**
 * What is a cargo good for in a building?
 * @param b The building.
 * @param cargo The cargo.
 * @return The stock it goes to, or std::nullopt if the building has no use for it.
 */
static std::optional<RtsStock> RtsGetCargoStock(const RtsBuilding *b, CargoType cargo)
{
	if (!b->IsFinished()) return std::nullopt;
	for (const RtsStockCargo &sc : _rts_stock_cargoes) {
		if (sc.building == b->type && GetCargoTypeByLabel(sc.cargo) == cargo) return sc.stock;
	}
	return std::nullopt;
}

/**
 * Add the cargo that a military building accepts on one of its tiles. Buildings only take cargo of their owner.
 * @param tile Any tile of the map.
 * @param owner The owner of the station.
 * @param[in,out] acceptance The accepted cargo, in eighths.
 */
void RtsAddAcceptedCargo(TileIndex tile, Owner owner, CargoArray &acceptance)
{
	if (!IsTileType(tile, TileType::Object) || !IsObjectType(tile, OBJECT_RTS_BUILDING) || !IsTileOwner(tile, owner)) return;
	const RtsBuilding *b = RtsGetBuildingAt(tile);
	if (b == nullptr || !b->IsFinished()) return;
	for (const RtsStockCargo &sc : _rts_stock_cargoes) {
		const CargoType cargo = GetCargoTypeByLabel(sc.cargo);
		if (sc.building == b->type && IsValidCargoType(cargo)) acceptance[cargo] += 8;
	}
}

/**
 * Bring cargo to the military buildings around a station, until their stocks are full.
 * @param st The station.
 * @param owner The company that delivers.
 * @param cargo The cargo.
 * @param amount The amount.
 * @param[out] found Is there a building that uses this cargo, even if it is full?
 * @return The amount that went into the stocks.
 */
uint RtsDeliverCargo(const Station *st, Owner owner, CargoType cargo, uint amount, bool &found)
{
	found = false;
	uint stored = 0;
	for (RtsBuilding *b : RtsBuilding::Iterate()) {
		const std::optional<RtsStock> stock = RtsGetCargoStock(b, cargo);
		if (!stock.has_value() || b->GetOwner() != owner) continue;
		bool near_station = false;
		for (TileIndex tile : b->GetArea()) near_station |= st->TileIsInCatchment(tile);
		if (!near_station) continue;

		found = true;
		uint16_t &current = b->stock[to_underlying(*stock)];
		const uint put = std::min<uint>(amount - stored, RTS_STOCK_MAX[to_underlying(*stock)] - current);
		current += put;
		stored += put;
	}
	return stored;
}

/* ---------------------------------------------------------------------------------------------- */
/* Work of the buildings                                                                            */
/* ---------------------------------------------------------------------------------------------- */

/**
 * A depot heals the squads around it and sends them new soldiers, for a part of the price of the squad.
 * Not while they fight.
 * @param b The depot.
 * @param owner Its owner.
 */
static void RtsDepotTick(const RtsBuilding *b, Owner owner)
{
	const uint phase = TimerGameTick::counter + b->index.base();
	const bool heal = phase % RTS_HEAL_INTERVAL == 0;
	bool refill = phase % RTS_REFILL_INTERVAL == 0;
	if (!heal && !refill) return;

	for (Squad *sq : Squad::Iterate()) {
		if (sq->owner != owner || sq->IsVehicle() || sq->IsInside() || Squad::IsValidID(sq->enemy)) continue;
		if (b->GetDistanceSquared(sq->x, sq->y) > static_cast<int64_t>(RTS_SERVICE_DISTANCE) * RTS_SERVICE_DISTANCE) continue;

		if (heal) {
			for (SoldierID id : sq->soldiers) {
				Soldier *s = Soldier::Get(id);
				if (s->IsAlive() && s->hp < RTS_SOLDIER_HP) {
					s->hp++;
					s->MarkDirty();
				}
			}
		}

		if (!refill || sq->state != SquadState::Idle || sq->ride_state == RtsRideState::Boarding || sq->soldiers.size() >= sq->full_size || !Soldier::CanAllocateItem()) continue;
		/* What one soldier of such a squad costs. */
		const RtsHireInfo &hi = RtsGetHireInfo(sq);
		const Money cost = hi.cost / hi.soldiers;
		if (GetAvailableMoney(owner) < cost) continue;
		const TileIndex exit = RtsNearestTileAround(b->GetArea(), sq->GetTile());
		if (exit == INVALID_TILE) continue;
		SubtractMoneyFromCompany(owner, CommandCost(ExpensesType::NewVehicles, cost));
		RtsAddSoldier(sq, TileX(exit) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2, TileY(exit) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2);
		refill = false; // One at a time.
	}
}

/**
 * A workshop repairs the vehicles around it. Not while they fight.
 * @param b The workshop.
 * @param owner Its owner.
 */
static void RtsWorkshopTick(const RtsBuilding *b, Owner owner)
{
	if ((TimerGameTick::counter + b->index.base()) % RTS_VEHICLE_REPAIR_INTERVAL != 0) return;
	for (const Squad *sq : Squad::Iterate()) {
		if (sq->owner != owner || !sq->IsVehicle() || sq->type == RtsUnitType::Train || sq->soldiers.empty() || Squad::IsValidID(sq->enemy)) continue; // Trains look for repairs themselves.
		if (b->GetDistanceSquared(sq->x, sq->y) > static_cast<int64_t>(RTS_SERVICE_DISTANCE) * RTS_SERVICE_DISTANCE) continue;
		Soldier *v = Soldier::Get(sq->soldiers.front());
		if (!v->IsAlive() || v->hp >= RtsUnitMaxHp(v->type)) continue;
		v->hp++;
		v->MarkDirty();
	}
}

/** Run one game tick of all buildings. */
void RtsBuildingTick()
{
	for (RtsBuilding *b : RtsBuilding::Iterate()) {
		if (b->hp == 0) {
			RtsCollapseBuilding(b);
			continue;
		}
		if (!b->IsFinished()) continue;

		const Owner owner = b->GetOwner();
		if (!Company::IsValidID(owner)) continue;
		b->Tick(owner, b->GetArea());
		if (b->type == RtsBuildingType::Depot) RtsDepotTick(b, owner);
		if (b->type == RtsBuildingType::Workshop) RtsWorkshopTick(b, owner);
	}
}

/**
 * Mix the buildings into the network checksum.
 * @param hash The checksum so far.
 * @return The new checksum.
 */
uint32_t RtsBuildingChecksum(uint32_t hash)
{
	for (const RtsBuilding *b : RtsBuilding::Iterate()) {
		for (uint32_t v : { static_cast<uint32_t>(b->index.base()), static_cast<uint32_t>(b->type), b->tile.base(), static_cast<uint32_t>(b->town.base()),
				static_cast<uint32_t>(b->GetOwner().base()), static_cast<uint32_t>(b->work), static_cast<uint32_t>(b->hp), static_cast<uint32_t>(b->repair) }) {
			hash = RtsMixChecksum(hash, v);
		}
		hash = b->Checksum(hash);
	}
	return hash;
}

/** Remove what does not fit together after loading a damaged savegame. */
void RtsBuildingAfterLoad()
{
	for (RtsBuilding *b : RtsBuilding::Iterate()) {
		if (b->type >= RtsBuildingType::End || b->tile >= Map::Size() || !IsTileType(b->tile, TileType::Object) || !IsObjectType(b->tile, OBJECT_RTS_BUILDING)) {
			delete b;
			continue;
		}
		std::erase_if(b->queue, [](const RtsOrder &order) { return order.hire >= RtsHire::End; });
	}
}

/* ---------------------------------------------------------------------------------------------- */
/* Engineers                                                                                        */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Engineers carry out an order to build or repair, and look for such work nearby when they have nothing to do.
 * @return \c true if they stand next to the building and work.
 */
bool Squad::FollowWorkOrder()
{
	if (!this->IsEngineers()) return false;

	const RtsBuilding *b = RtsBuilding::GetIfValid(this->work);
	if (b != nullptr && (b->GetOwner() != this->owner || !b->NeedsWork())) b = nullptr;
	const uint phase = TimerGameTick::counter + this->index.base();
	bool start = false;
	if (b == nullptr) {
		if (this->work != RtsBuildingID::Invalid()) {
			this->work = RtsBuildingID::Invalid();
			this->need_posts = true;
		}
		const bool busy = this->state != SquadState::Idle || Squad::IsValidID(this->enemy) || this->target != SquadID::Invalid() || this->fire_civ != CivilianID::Invalid() ||
			this->fire_tile != INVALID_TILE || !this->dig_tiles.empty() || this->board != SquadID::Invalid() || this->enter != RtsBuildingID::Invalid() || this->way != INVALID_TILE;
		if (busy || phase % RTS_WORK_THINK_INTERVAL != 0) return false;

		int64_t best = static_cast<int64_t>(RTS_WORK_HELP_DISTANCE) * RTS_WORK_HELP_DISTANCE;
		for (const RtsBuilding *o : RtsBuilding::Iterate()) {
			if (o->GetOwner() != this->owner || !o->NeedsWork()) continue;
			const int64_t d = o->GetDistanceSquared(this->x, this->y);
			if (d < best) {
				b = o;
				best = d;
			}
		}
		if (b == nullptr) return false;
		this->work = b->index;
		start = true;
	}

	if (b->GetDistanceSquared(this->x, this->y) <= static_cast<int64_t>(RTS_BUILDING_REACH) * RTS_BUILDING_REACH && RtsIsTileWalkable(this->GetTile())) {
		if (this->state != SquadState::Idle) this->Stop();
		const Point centre = b->GetCentre();
		if (!Squad::IsValidID(this->enemy)) this->facing = RtsTurnTowards(this->facing, centre.x - this->x, centre.y - this->y);
		return true;
	}

	/* Walk there. When it cannot be reached, try again now and then. */
	if (this->state == SquadState::Idle && (start || phase % RTS_WORK_RETRY_INTERVAL == 0)) {
		const TileIndex goal = RtsNearestTileAround(b->GetArea(), this->GetTile());
		if (goal != INVALID_TILE) this->GoTo(goal);
	}
	return false;
}

/**
 * Engineers carry out an order to blow up or repair a road, track or bridge. When they have nothing to do,
 * they look for broken ones nearby and repair them.
 * @param[out] place Where they work.
 * @return \c true if they are there and work.
 */
bool Squad::FollowWayOrder(Point &place)
{
	if (!this->IsEngineers()) return false;

	const uint phase = TimerGameTick::counter + this->index.base();
	bool start = false;
	if (this->way != INVALID_TILE && (RtsGetWayTile(this->way) != this->way || RtsIsWayBroken(this->way) != this->way_repair)) {
		/* It is repaired, or somebody else blew it up. */
		RtsOnSquadOrderChanged(this);
		this->way = INVALID_TILE;
		this->way_work = 0;
		this->need_posts = true;
	}
	if (this->way == INVALID_TILE) {
		const bool busy = this->state != SquadState::Idle || Squad::IsValidID(this->enemy) || this->target != SquadID::Invalid() || this->fire_civ != CivilianID::Invalid() ||
			this->fire_tile != INVALID_TILE || !this->dig_tiles.empty() || this->board != SquadID::Invalid() || this->enter != RtsBuildingID::Invalid() ||
			this->work != RtsBuildingID::Invalid() || this->ride_state != RtsRideState::None;
		if (busy || phase % RTS_WORK_THINK_INTERVAL != 0) return false;
		this->way = RtsFindWayToRepair(this->owner, this->x, this->y, RTS_WORK_HELP_DISTANCE);
		if (this->way == INVALID_TILE) return false;
		this->way_repair = true;
		this->way_work = 0;
		start = true;
	}

	/* At a bridge they work at one of its ends. When the closest one cannot be reached, they try the other one next. */
	std::array<TileIndex, 2> ends = { this->way, RtsIsBridgeWay(this->way) ? GetOtherBridgeEnd(this->way) : this->way };
	auto centre = [](TileIndex tile) { return Point{ static_cast<int>(TileX(tile)) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2, static_cast<int>(TileY(tile)) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2 }; };
	auto distance = [&](TileIndex tile) { return RtsDistanceSquared(this->x, this->y, centre(tile).x, centre(tile).y); };
	if (distance(ends[1]) < distance(ends[0])) std::swap(ends[0], ends[1]);

	place = centre(ends[0]);
	if (distance(ends[0]) <= static_cast<int64_t>(RTS_TILE_UNITS) * RTS_TILE_UNITS && RtsIsTileWalkable(this->GetTile())) {
		if (this->state != SquadState::Idle) this->Stop();
		return true;
	}

	/* Walk there. When it cannot be reached, try again now and then. */
	if (this->state == SquadState::Idle && (start || phase % RTS_WORK_RETRY_INTERVAL == 0)) {
		this->GoTo(ends[start ? 0 : phase / RTS_WORK_RETRY_INTERVAL % 2]);
	}
	return false;
}

/** An engineer works for one tick on the charge, or on the repair. */
void Squad::WayWork()
{
	if (TimerGameTick::counter % 16 == 0) RtsMarkWayBarDirty(this->x, this->y);
	if (this->way_repair) {
		RtsAddRepairWork(this->way);
	} else if (this->way_work < UINT16_MAX) {
		this->way_work++;
	}
}

/**
 * The charge is ready: the engineers light the fuse and run.
 * @param place Where the charge is.
 */
void Squad::LightFuse(const Point &place)
{
	const TileIndex way = this->way;
	RtsMarkWayBarDirty(this->x, this->y);
	RtsPlantCharge(way, place.x, place.y, this->owner);
	RtsOnSquadOrderChanged(this);
	this->ClearOrders();

	/* Back to where they came from, or else to any other side, but not over the bridge. */
	static constexpr int DISTANCE = 4 * RTS_TILE_UNITS;
	static const uint turns[] = { 4, 3, 5, 2, 6, 1, 7, 0 };
	for (uint turn : turns) {
		const Point f = RtsDirectionVector(static_cast<Direction>((to_underlying(this->facing) + turn) % 8));
		const int32_t x = place.x + f.x * DISTANCE / 256;
		const int32_t y = place.y + f.y * DISTANCE / 256;
		const TileIndex tile = RtsTileAt(x, y);
		if (RtsGetWayTile(tile) == way || !RtsIsTileWalkable(tile) || !RtsIsStraightWalkable(this->x, this->y, x, y)) continue;
		this->GoTo(tile);
		return;
	}
}

/* ---------------------------------------------------------------------------------------------- */
/* Pillboxes                                                                                        */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Is there a finished pillbox on a tile?
 * @param tile The tile.
 * @return \c true if soldiers on the tile are inside a pillbox.
 */
bool RtsIsBunkerTile(TileIndex tile)
{
	const RtsBuilding *b = RtsGetBuildingAt(tile);
	return b != nullptr && b->type == RtsBuildingType::Pillbox && b->IsFinished();
}

/**
 * The squad inside a pillbox.
 * @param b The pillbox.
 * @return The squad, or \c nullptr if it is empty.
 */
Squad *RtsGetGarrison(const RtsBuilding *b)
{
	for (Squad *sq : Squad::Iterate()) {
		if (sq->bunker == b->index) return sq;
	}
	return nullptr;
}

/**
 * Is a pillbox empty, and is no other squad on its way to it?
 * @param b The pillbox.
 * @param for_squad The squad that wants to get in.
 * @return \c true if the squad can get in.
 */
bool RtsIsBunkerFree(const RtsBuilding *b, const Squad *for_squad)
{
	for (const Squad *sq : Squad::Iterate()) {
		if (sq == for_squad) continue;
		if (sq->bunker == b->index || sq->enter == b->index) return false;
	}
	return true;
}

/** Carry out an order to get into a pillbox: walk to it, and get in when everybody is there. */
void Squad::FollowEnterOrder()
{
	if (this->enter == RtsBuildingID::Invalid()) return;

	RtsBuilding *b = RtsBuilding::GetIfValid(this->enter);
	if (b == nullptr || b->GetOwner() != this->owner) {
		this->enter = RtsBuildingID::Invalid();
		this->board_wait = 0;
		return;
	}

	constexpr int64_t reach2 = static_cast<int64_t>(RTS_BUILDING_REACH) * RTS_BUILDING_REACH;
	if (b->GetDistanceSquared(this->x, this->y) > reach2) {
		this->board_wait = 0;
		/* Stopped somewhere else: there is no way to it. */
		if (this->state == SquadState::Idle) this->enter = RtsBuildingID::Invalid();
		return;
	}

	if (this->state != SquadState::Idle) this->Stop();
	this->board_wait++;
	if (this->board_wait < RTS_ENTER_PATIENCE) {
		for (SoldierID id : this->soldiers) {
			const Soldier *s = Soldier::Get(id);
			if (s->IsAlive() && b->GetDistanceSquared(s->x, s->y) > reach2) return;
		}
	}

	/* Everybody in: the soldiers stand in a ring behind the slits. */
	this->ClearOrders();
	this->bunker = b->index;
	this->need_posts = false;
	const Point c = b->GetCentre();
	this->x = this->seg_x = c.x;
	this->y = this->seg_y = c.y;
	for (SoldierID id : this->soldiers) {
		Soldier *s = Soldier::Get(id);
		static const int8_t ring[RTS_MAX_SQUAD_SIZE][2] = {
			{ 88, 0 }, { -88, 0 }, { 0, 88 }, { 0, -88 }, { 76, 44 }, { -76, -44 }, { -44, 76 }, { 44, -76 }, { 44, 76 }, { -44, -76 }, { 76, -44 }, { -76, 44 },
		};
		s->MarkDirty();
		s->x = c.x + ring[s->slot % RTS_MAX_SQUAD_SIZE][0];
		s->y = c.y + ring[s->slot % RTS_MAX_SQUAD_SIZE][1];
		s->in_bunker = true;
		s->has_post = false;
		s->moving = false;
		s->digging = false;
		s->UpdateDrawCache();
	}
	b->MarkDirty();
}

/** Get out of the pillbox: the soldiers walk to the nearest free tile. */
void Squad::LeaveBunker()
{
	if (!this->IsInBunker()) return;
	const RtsBuilding *b = RtsBuilding::GetIfValid(this->bunker);
	this->bunker = RtsBuildingID::Invalid();
	this->need_posts = true;
	for (SoldierID id : this->soldiers) {
		Soldier *s = Soldier::Get(id);
		s->in_bunker = false;
		s->UpdateDrawCache();
		s->MarkDirty();
	}
	if (b == nullptr) return;
	b->MarkDirty();
	const Point f = RtsDirectionVector(this->facing);
	/* Away from the enemy. */
	const TileIndex exit = RtsNearestTileAround(b->GetArea(), RtsTileAt(this->x - f.x * 2, this->y - f.y * 2));
	if (exit != INVALID_TILE) this->GoTo(exit);
}

/** Run one game tick of a squad in a pillbox: it only looks for enemies and shoots. */
void Squad::BunkerTick()
{
	this->UpdateEnemy();
	RtsSquadFollowFireOrder(this);
	this->need_posts = false;
	for (SoldierID id : this->soldiers) {
		Soldier *s = Soldier::Get(id);
		if (!s->IsAlive()) continue;
		s->moving = false;
		RtsSoldierCombatTick(this, s);
	}
}
