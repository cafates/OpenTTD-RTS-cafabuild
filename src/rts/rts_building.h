/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_building.h Military buildings: barracks, workshops, depots and pillboxes, and the hiring of units.
 *
 * On the map a building is an Object of type #OBJECT_RTS_BUILDING; the owner is the owner of its tiles.
 * Everything else about it (work done, hit points, hiring) is in the pool here.
 */

#ifndef RTS_BUILDING_H
#define RTS_BUILDING_H

#include "rts_type.h"
#include "../company_type.h"
#include "../economy_type.h"
#include "../strings_type.h"
#include "../tilearea_type.h"
#include "../town_type.h"
#include "../cargo_type.h"
#include "../core/geometry_type.hpp"

using RtsBuildingPool = Pool<RtsBuilding, RtsBuildingID, 16>;
extern RtsBuildingPool _rts_building_pool;

/** Properties of a kind of building. */
struct RtsBuildingInfo {
	std::string_view name; ///< Name in console commands.
	StringID string; ///< Name for players.
	Money cost; ///< Price.
	uint8_t size; ///< Width and length in tiles.
	uint8_t height; ///< Height of the picture in world pixels, for sorting and redrawing.
	uint16_t work; ///< Work to build it, in engineer ticks (a tick is 27 ms).
	uint16_t hp; ///< Hit points of the finished building.
	uint8_t armour; ///< Compared with RtsWeaponInfo::penetration, like the armour of vehicles.
	bool near_town; ///< Must it stand near a town of its owner? Such buildings go to the new owner of the town.
};

const RtsBuildingInfo &RtsGetBuildingInfo(RtsBuildingType type);

/** Amounts of cargo, indexed by #RtsStock. */
using RtsStockArray = std::array<uint16_t, to_underlying(RtsStock::End)>;

/** Most cargo of each kind of use that a building can store. */
static constexpr RtsStockArray RTS_STOCK_MAX = { 300, 150 };

/** Properties of a unit that can be hired. */
struct RtsHireInfo {
	std::string_view name; ///< Name in console commands.
	StringID string; ///< Name for players.
	Money cost; ///< Price.
	uint16_t ticks; ///< Time to train or build it.
	RtsUnitType type; ///< Infantry or a kind of vehicle.
	RtsWeapon weapon; ///< Weapon of infantry.
	uint8_t soldiers; ///< Number of soldiers of infantry.
	RtsStockArray cargo; ///< Cargo for the full discount and the full speed.
};

const RtsHireInfo &RtsGetHireInfo(RtsHire hire);

/** Every minute a unit costs this part of its price, in percent. */
static constexpr int RTS_UPKEEP_PERCENT = 5;

const RtsHireInfo &RtsGetHireInfo(const Squad *sq);
Money RtsGetUpkeep(const Squad *sq);

/** A unit that was ordered and paid for. */
struct RtsOrder {
	RtsHire hire = RtsHire::End; ///< The unit.
	RtsStockArray used{}; ///< Cargo that went into it.

	Money GetCost() const;
	uint GetTicks() const;
};

/**
 * A place that hires units: a building, or a town (engineers).
 * Hiring costs money only, but cargo from the stock makes it cheaper and faster.
 */
struct RtsProduction {
	static constexpr size_t MAX_QUEUE = 8; ///< Most units waiting at one place.

	std::vector<RtsOrder> queue{}; ///< Units that were paid for; the first one is being trained.
	uint16_t progress = 0; ///< Ticks the first unit has been in training.
	TileIndex rally = INVALID_TILE; ///< New units walk to this tile.
	RtsStockArray stock{}; ///< Delivered cargo.

	RtsOrder MakeOrder(RtsHire hire) const;
	void AddOrder(const RtsOrder &order);
	void CancelOrder(size_t position);
	bool Tick(Owner owner, const TileArea &area);
	void Refund(Owner owner);
	uint32_t Checksum(uint32_t hash) const;
};

/** A military building. */
struct RtsBuilding : RtsBuildingPool::PoolItem<&_rts_building_pool>, RtsProduction {
	RtsBuildingType type = RtsBuildingType::Barracks; ///< Kind of building.
	TileIndex tile = INVALID_TILE; ///< Northern tile.
	TownID town = TownID::Invalid(); ///< The town it belongs to, for buildings that must be near one.
	uint16_t work = 0; ///< Work done so far, in engineer ticks.
	uint16_t hp = 1; ///< Hit points left. A building without any collapses at the end of the tick.
	uint8_t repair = 0; ///< Engineer ticks towards the next repaired hit point.

	RtsBuilding(RtsBuildingID index) : RtsBuildingPool::PoolItem<&_rts_building_pool>(index) {}
	RtsBuilding(RtsBuildingID index, RtsBuildingType type, TileIndex tile, TownID town) :
		RtsBuildingPool::PoolItem<&_rts_building_pool>(index), type(type), tile(tile), town(town) {}
	~RtsBuilding();

	/** @return Properties of this kind of building. */
	inline const RtsBuildingInfo &GetInfo() const { return RtsGetBuildingInfo(this->type); }
	/** @return Is it finished? */
	inline bool IsFinished() const { return this->work >= this->GetInfo().work; }
	/** @return Can engineers do something here? */
	inline bool NeedsWork() const { return !this->IsFinished() || this->hp < this->GetInfo().hp; }
	Owner GetOwner() const;
	TileArea GetArea() const;
	Point GetCentre() const;
	int64_t GetDistanceSquared(int32_t x, int32_t y) const;
	Point GetWorkSpot(int32_t x, int32_t y, uint slot, uint count) const;
	void AddWork();
	void MarkDirty() const;
};

/** Engineers and squads that get into a pillbox must be this close to the walls (RTS units, 1.5 tiles). */
static constexpr int RTS_BUILDING_REACH = RTS_TILE_UNITS * 3 / 2;
/** Nobody can build this close to an enemy, in tiles. */
static constexpr uint RTS_BUILD_ENEMY_DISTANCE = 8;

std::optional<RtsBuildingType> RtsParseBuilding(std::string_view name);
std::optional<RtsHire> RtsParseHire(std::string_view name);
std::span<const RtsHire> RtsGetHireOptions(RtsBuildingType type);
std::span<const RtsHire> RtsGetTownHireOptions();

RtsBuilding *RtsGetBuildingAt(TileIndex tile);
RtsBuilding *RtsPlaceBuilding(RtsBuildingType type, TileIndex tile, Owner owner, TownID town);
void RtsDamageBuilding(TileIndex tile, uint damage, uint penetration);
bool RtsCanHurtBuilding(const Squad *sq, const RtsBuilding *b);
bool RtsIsBunkerTile(TileIndex tile);
Squad *RtsGetGarrison(const RtsBuilding *b);
bool RtsIsBunkerFree(const RtsBuilding *b, const Squad *for_squad);
TileIndex RtsNearestTileAround(const TileArea &area, TileIndex from);
void RtsBuildingTick();
uint32_t RtsBuildingChecksum(uint32_t hash);
void RtsBuildingAfterLoad();
void RtsCaptureBuildings(TownID town, Owner old_owner, Owner new_owner);

/** Delivering cargo to a military building pays this part of the normal income. */
static constexpr int RTS_DELIVERY_PAY_DIVISOR = 5;

bool RtsUsesStock(RtsBuildingType type);

/* Hooks in economy.cpp, station_cmd.cpp and station_gui.cpp. */
void RtsAddAcceptedCargo(TileIndex tile, Owner owner, CargoArray &acceptance);
uint RtsDeliverCargo(const Station *st, Owner owner, CargoType cargo, uint amount, bool &found);

/* Hooks in object_cmd.cpp. */
void RtsOnBuildingCleared(TileIndex tile);
StringID RtsGetBuildingName(TileIndex tile);

/**
 * Mix a number into a checksum (FNV-1a).
 * @param hash The checksum so far.
 * @param v The number.
 * @return The new checksum.
 */
inline uint32_t RtsMixChecksum(uint32_t hash, uint32_t v)
{
	for (int i = 0; i < 4; i++) {
		hash ^= (v >> (i * 8)) & 0xFF;
		hash *= 16777619U;
	}
	return hash;
}

#endif /* RTS_BUILDING_H */
