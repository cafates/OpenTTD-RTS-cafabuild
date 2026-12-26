/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_ways.cpp Roads, railways and bridges that are damaged, blown up and repaired.
 *
 * Shells, rockets and the charges of engineers damage the road or track below them, whoever owns it. With enough damage
 * it breaks: what was on it is destroyed, and nobody can drive there until engineers repair it. A bridge breaks as a whole:
 * everything on it falls down, and units cannot walk over it either.
 *
 * The road or track stays on the map. The path finders and the vehicles ask RtsIsWayBroken() before they enter a tile,
 * and act as if there was no road or track. The building tools refuse to change a broken tile.
 *
 * Everything here runs in the game loop on every client: integer maths only, and always in the same order.
 */

#include "../stdafx.h"
#include "../core/backup_type.hpp"
#include "../debug.h"
#include "../bridge_map.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../direction_func.h"
#include "../landscape.h"
#include "../map_func.h"
#include "../news_func.h"
#include "../pbs.h"
#include "../rail_map.h"
#include "../road_func.h"
#include "../road_map.h"
#include "../roadveh.h"
#include "../strings_func.h"
#include "../tilearea_type.h"
#include "../town.h"
#include "../train.h"
#include "../tunnelbridge.h"
#include "../tunnelbridge_map.h"
#include "../vehicle_func.h"
#include "../viewport_func.h"
#include "../pathfinder/yapf/yapf_cache.h"
#include "../timer/timer_game_tick.h"
#include "rts_civilian.h"
#include "rts_combat.h"
#include "rts_effects.h"
#include "rts_gui.h"
#include "rts_pathfind.h"
#include "rts_sound.h"
#include "rts_unit.h"
#include "rts_vehicle.h"
#include "rts_train.h"
#include "rts_ways.h"

#include "table/strings.h"

#include "../safeguards.h"

/** Damage that breaks a road or rail tile: three shells of a tank. */
static constexpr uint RTS_WAY_HP = 600;
/** Damage that breaks a bridge. */
static constexpr uint RTS_BRIDGE_HP = 3000;
/** Damage that disappears every day, from ways that are not broken. */
static constexpr uint RTS_WAY_DAILY_REPAIR = 5;
/** Engineer ticks to repair a road or rail tile: about 8 seconds for a brigade of 4. */
static constexpr uint RTS_WAY_REPAIR_WORK = 1200;
/** Engineer ticks to repair each tile of a bridge between its ends, in addition to #RTS_WAY_REPAIR_WORK. */
static constexpr uint RTS_BRIDGE_REPAIR_WORK = 600;
/** Repairing even the longest bridge does not take more engineer ticks than this. */
static constexpr uint RTS_MAX_REPAIR_WORK = 30000;
/** Engineer ticks to place a charge on a road or track: about 8 seconds for a brigade of 4. */
static constexpr uint RTS_WAY_DEMOLITION_WORK = 1200;
/** Engineer ticks to place the charges on a bridge: about 20 seconds for a brigade of 4. */
static constexpr uint RTS_BRIDGE_DEMOLITION_WORK = 3000;
/** How far the explosion of a charge hurts people, in RTS units. */
static constexpr int RTS_CHARGE_BLAST_RADIUS = 320;
/** Damage in the middle of that explosion. */
static constexpr uint RTS_CHARGE_BLAST_DAMAGE = 100;
/** Military vehicles this close to a charge are damaged too (RTS units). */
static constexpr int RTS_CHARGE_VEHICLE_RADIUS = 176;
/** Damage of those vehicles. */
static constexpr uint RTS_CHARGE_VEHICLE_DAMAGE = 400;
/** The fuse sparks this often, in ticks. */
static constexpr uint RTS_FUSE_SPARK_INTERVAL = 12;

std::map<TileIndex, RtsWay> _rts_ways;
std::vector<RtsCharge> _rts_charges;

/** All broken tiles in ascending order, with both ends of bridges. Made from #_rts_ways, for the path finders. */
static std::vector<TileIndex> _rts_broken_tiles;

/* ---------------------------------------------------------------------------------------------- */
/* Properties                                                                                       */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Is the road, track or bridge on a tile broken?
 * @param tile The tile; for a bridge one of its ends.
 * @return \c true if nobody can drive there.
 */
bool RtsIsWayBroken(TileIndex tile)
{
	/* The sea may have taken it since the list was made. */
	return !_rts_broken_tiles.empty() && std::ranges::binary_search(_rts_broken_tiles, tile) && RtsGetWayTile(tile) != INVALID_TILE;
}

/**
 * Broken roads, tracks and bridges cannot be changed or removed with the building tools.
 * @param tile The tile.
 * @return An error if it is broken.
 */
CommandCost RtsCheckWayIsIntact(TileIndex tile)
{
	/* The sea does not ask. */
	if (_current_company == OWNER_WATER || !RtsIsWayBroken(tile)) return CommandCost();
	return CommandCost(STR_ERROR_RTS_WAY_BROKEN);
}

/**
 * The tile that identifies a road, track or bridge that can be damaged.
 * @param tile Any tile. Water below a bridge counts as the bridge, like for the units.
 * @return The tile; for a bridge the end with the lower number. INVALID_TILE if there is nothing.
 */
TileIndex RtsGetWayTile(TileIndex tile)
{
	if (tile >= Map::Size() || !IsValidTile(tile)) return INVALID_TILE;
	switch (GetTileType(tile)) {
		case TileType::Railway: return IsRailDepotTile(tile) ? INVALID_TILE : tile;
		case TileType::Road: return IsRoadDepotTile(tile) ? INVALID_TILE : tile;
		case TileType::TunnelBridge:
			if (!IsBridge(tile) || GetTunnelBridgeTransportType(tile) == TransportType::Water) return INVALID_TILE;
			return std::min(tile, GetOtherBridgeEnd(tile));
		case TileType::Water:
			if (!IsBridgeAbove(tile) || GetTunnelBridgeTransportType(GetSouthernBridgeEnd(tile)) == TransportType::Water) return INVALID_TILE;
			return std::min(GetNorthernBridgeEnd(tile), GetSouthernBridgeEnd(tile));
		default: return INVALID_TILE;
	}
}

/**
 * Is it a bridge?
 * @param way The way, see RtsGetWayTile().
 * @return \c true for a bridge.
 */
bool RtsIsBridgeWay(TileIndex way)
{
	return IsBridgeTile(way);
}

/**
 * The tiles where vehicles enter a way.
 * @param way The way.
 * @return The tile, or both ends of a bridge.
 */
static std::vector<TileIndex> RtsGetWayTiles(TileIndex way)
{
	if (RtsIsBridgeWay(way)) return { way, GetOtherBridgeEnd(way) };
	return { way };
}

/**
 * How much damage a way takes until it breaks.
 * @param way The way.
 * @return The damage.
 */
uint RtsGetWayHitPoints(TileIndex way)
{
	return RtsIsBridgeWay(way) ? RTS_BRIDGE_HP : RTS_WAY_HP;
}

/**
 * How much work it is to repair a broken way.
 * @param way The way.
 * @return Engineer ticks.
 */
uint RtsGetWayRepairWork(TileIndex way)
{
	if (!RtsIsBridgeWay(way)) return RTS_WAY_REPAIR_WORK;
	return std::min(RTS_MAX_REPAIR_WORK, RTS_WAY_REPAIR_WORK + RTS_BRIDGE_REPAIR_WORK * GetTunnelBridgeLength(way, GetOtherBridgeEnd(way)));
}

/**
 * How much work it is to place a charge.
 * @param way The way.
 * @return Engineer ticks.
 */
uint RtsGetDemolitionWork(TileIndex way)
{
	return RtsIsBridgeWay(way) ? RTS_BRIDGE_DEMOLITION_WORK : RTS_WAY_DEMOLITION_WORK;
}

/**
 * The owner of a way.
 * @param way The way.
 * @return A company, OWNER_TOWN or OWNER_NONE.
 */
static Owner RtsGetWayOwner(TileIndex way)
{
	const bool rail = IsTileType(way, TileType::Railway) || IsLevelCrossingTile(way) || (RtsIsBridgeWay(way) && GetTunnelBridgeTransportType(way) == TransportType::Rail);
	if (rail) return GetTileOwner(way);
	return GetRoadOwner(way, HasTileRoadType(way, RoadTramType::Road) ? RoadTramType::Road : RoadTramType::Tram);
}

/**
 * The point of a way that is closest to a point: on the bridge from one end to the other, else the middle of the tile.
 * @param way The way.
 * @param from_x X of the other point in RTS units.
 * @param from_y Y of the other point in RTS units.
 * @return The point in RTS units.
 */
Point RtsGetWayPoint(TileIndex way, int32_t from_x, int32_t from_y)
{
	const TileIndex end = RtsGetWayTiles(way).back(); // Always further south.
	const int32_t x0 = TileX(way) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2;
	const int32_t y0 = TileY(way) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2;
	const int32_t x1 = TileX(end) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2;
	const int32_t y1 = TileY(end) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2;
	return { Clamp(from_x, x0, x1), Clamp(from_y, y0, y1) };
}

/**
 * The middle of a way.
 * @param way The way.
 * @return The point in RTS units.
 */
Point RtsGetWayCentre(TileIndex way)
{
	const TileIndex end = RtsGetWayTiles(way).back();
	return { static_cast<int32_t>(TileX(way) + TileX(end) + 1) * RTS_TILE_UNITS / 2, static_cast<int32_t>(TileY(way) + TileY(end) + 1) * RTS_TILE_UNITS / 2 };
}

/** Make the list of broken tiles after a change of #_rts_ways. */
static void RtsUpdateBrokenTiles()
{
	_rts_broken_tiles.clear();
	for (const auto &[tile, w] : _rts_ways) {
		if (!w.broken || RtsGetWayTile(tile) != tile) continue;
		for (TileIndex t : RtsGetWayTiles(tile)) _rts_broken_tiles.push_back(t);
	}
	std::ranges::sort(_rts_broken_tiles);
}

/**
 * Redraw a way.
 * @param way The way.
 */
static void RtsMarkWayDirty(TileIndex way)
{
	if (RtsIsBridgeWay(way)) {
		MarkBridgeDirty(way);
		/* The rubble below it too. */
		for (TileIndex t : TileArea(way, GetOtherBridgeEnd(way))) MarkTileDirtyByTile(t);
		return;
	}
	MarkTileDirtyByTile(way);
	/* The earth around a crater is a bit larger than the tile. */
	constexpr int zb = static_cast<int>(ZOOM_BASE);
	const int x = TileX(way) * TILE_SIZE + TILE_SIZE / 2;
	const int y = TileY(way) * TILE_SIZE + TILE_SIZE / 2;
	const Point pt = RemapCoords(x, y, GetSlopePixelZ(x, y));
	MarkAllViewportsDirty(pt.x - 36 * zb, pt.y - 28 * zb, pt.x + 36 * zb, pt.y + 24 * zb);
}

/* ---------------------------------------------------------------------------------------------- */
/* Breaking                                                                                         */
/* ---------------------------------------------------------------------------------------------- */

/**
 * The tracks of a tile.
 * @param tile The tile, part of a way.
 * @return The tracks, none if it is a road.
 */
static TrackBits RtsGetWayTracks(TileIndex tile)
{
	if (IsTileType(tile, TileType::Railway)) return GetTrackBits(tile);
	if (IsLevelCrossingTile(tile)) return GetCrossingRailTrack(tile);
	if (IsBridgeTile(tile) && GetTunnelBridgeTransportType(tile) == TransportType::Rail) return DiagDirToDiagTrack(GetTunnelBridgeDirection(tile));
	return {};
}

/**
 * Tell the path finders and the signals of the crossings that a way was broken or repaired.
 * @param way The way.
 */
static void RtsNotifyWayChanged(TileIndex way)
{
	for (TileIndex tile : RtsGetWayTiles(way)) {
		for (Track track : RtsGetWayTracks(tile)) YapfNotifyTrackLayoutChange(tile, track);
		if (IsLevelCrossingTile(tile)) UpdateLevelCrossing(tile, false);
	}
}

/**
 * Destroy the trains and road vehicles that are at least partly on a way.
 * @param tiles The tiles of the way.
 */
static void RtsDestroyTraffic(const std::vector<TileIndex> &tiles)
{
	/* The order of the vehicles on a tile is not the same everywhere: sort them. */
	std::vector<VehicleID> fronts;
	std::vector<VehicleID> falling;
	for (TileIndex tile : tiles) {
		for (Vehicle *v : VehiclesOnTile(tile)) {
			if (v->type != VehicleType::Train && v->type != VehicleType::Road) continue;
			/* The armour of a train stands a crater below it, but nothing helps when a bridge falls down. */
			if (RtsIsArmouredCar(v) && !IsTileType(tile, TileType::TunnelBridge)) continue;
			if (v->First()->IsFrontEngine() && !v->First()->vehstatus.Test(VehState::Crashed)) fronts.push_back(v->First()->index);
			if (v->type == VehicleType::Train ? Train::From(v)->track == Track::Wormhole : RoadVehicle::From(v)->state == RVSB_WORMHOLE) falling.push_back(v->index);
		}
	}
	std::ranges::sort(fronts);
	fronts.erase(std::unique(fronts.begin(), fronts.end()), fronts.end());
	for (VehicleID id : fronts) RtsDestroyVehicle(Vehicle::Get(id));

	/* What was on the bridge falls down and is not seen any more. */
	std::ranges::sort(falling);
	for (VehicleID id : falling) {
		Vehicle *v = Vehicle::Get(id);
		if (v->vehstatus.Test(VehState::Hidden)) continue;
		RtsAddImpact(RtsEffectType::Explosion, v->x_pos * RTS_SUBPIXELS, v->y_pos * RTS_SUBPIXELS, 0);
		v->MarkAllViewportsDirty();
		v->vehstatus.Set(VehState::Hidden);
	}
}

/**
 * The deck of a bridge breaks: the units and civilians on it fall down.
 * @param way The bridge. It is not marked as broken yet.
 * @param breaker Who did it.
 */
static void RtsDropUnits(TileIndex way, Owner breaker)
{
	auto on_deck = [way](TileIndex tile) { return RtsIsBridgeDeck(tile) && RtsGetWayTile(tile) == way; };

	for (Soldier *s : Soldier::Iterate()) {
		if (!s->IsOnMap() || !on_deck(s->GetTile())) continue;
		RtsLoseHp(s, s->hp);
		if (!s->IsVehicle()) continue;
		for (const Squad *passengers : Squad::Iterate()) {
			if (passengers->carrier != s->squad) continue;
			for (SoldierID id : passengers->soldiers) Soldier::Get(id)->hp = 0;
		}
	}
	for (Civilian *c : Civilian::Iterate()) {
		if (c->IsVisible() && on_deck(c->GetTile())) RtsHitCivilian(c, RTS_CIVILIAN_HP, breaker, false, c->x, c->y);
	}
	/* Squads that were only partly on the bridge gather around somebody who is still alive. */
	for (Squad *sq : Squad::Iterate()) {
		if (sq->IsInside() || !on_deck(sq->GetTile())) continue;
		for (SoldierID id : sq->soldiers) {
			const Soldier *s = Soldier::Get(id);
			if (!s->IsAlive()) continue;
			sq->x = s->x;
			sq->y = s->y;
			if (sq->state == SquadState::Moving) {
				sq->state = SquadState::NeedPath;
			} else if (sq->state == SquadState::Idle) {
				sq->Stop();
			}
			break;
		}
	}
}

/**
 * Units on their way over a bridge look for another way.
 * @param way The bridge.
 */
static void RtsReplanPaths(TileIndex way)
{
	const TileArea area(way, GetOtherBridgeEnd(way));
	for (Squad *sq : Squad::Iterate()) {
		if (sq->state != SquadState::Moving) continue;
		TileIndex from = sq->GetTile();
		for (size_t i = sq->path_pos; i < sq->path.size(); i++) {
			const TileIndex to = sq->path[i];
			if (area.Intersects(TileArea(from, to))) {
				sq->state = SquadState::NeedPath;
				break;
			}
			from = to;
		}
	}
}

/**
 * A road, track or bridge breaks.
 * @param w The way.
 */
static void RtsBreakWay(RtsWay &w)
{
	const TileIndex way = w.tile;
	const bool bridge = RtsIsBridgeWay(way);
	const std::vector<TileIndex> tiles = RtsGetWayTiles(way);
	const Owner owner = RtsGetWayOwner(way);
	const Point centre = RtsGetWayCentre(way);
	const bool own = owner == _local_company || w.breaker == _local_company;
	Debug(Facility::Misc, Severity::Debug1, "[rts] tick {}: {} at {}x{} of {} is broken by {}", TimerGameTick::counter, bridge ? "bridge" : "way", TileX(way), TileY(way), owner, w.breaker);

	if (bridge) {
		uint16_t delay = 0;
		for (TileIndex t : TileArea(way, tiles.back())) {
			RtsAddImpact(RtsEffectType::BigExplosion, TileX(t) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2, TileY(t) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2, delay);
			delay += 4;
		}
	} else {
		RtsAddImpact(RtsEffectType::BigExplosion, centre.x, centre.y, 0);
	}
	RtsPlaySound(RtsSound::BigExplosion, centre.x, centre.y, own);

	RtsDestroyTraffic(tiles);
	if (bridge) RtsDropUnits(way, w.breaker);

	/* Trains on their way here have to plan again. */
	std::vector<Train *> trains;
	for (TileIndex tile : tiles) {
		for (Track track : RtsGetWayTracks(tile) & GetReservedTrackbits(tile)) {
			Train *t = GetTrainForReservation(tile, track);
			if (t == nullptr || t->vehstatus.Test(VehState::Crashed)) continue;
			FreeTrainTrackReservation(t);
			trains.push_back(t);
		}
	}

	w.broken = true;
	w.damage = 0;
	w.work = 0;
	RtsUpdateBrokenTiles();
	RtsNotifyWayChanged(way);
	for (Train *t : trains) TryPathReserve(t, true);
	if (bridge) RtsReplanPaths(way);
	RtsMarkWayDirty(way);

	/* The town blames whoever did it, as if he had used dynamite in peace. */
	if (owner == OWNER_TOWN) {
		AutoRestoreBackup rating_company(_current_company, w.breaker);
		ChangeTownRating(ClosestTownFromTile(way, UINT_MAX), bridge ? RATING_TUNNEL_BRIDGE_DOWN_STEP : RATING_ROAD_DOWN_STEP_INNER,
			bridge ? RATING_TUNNEL_BRIDGE_MINIMUM : RATING_ROAD_MINIMUM, DoCommandFlag::Execute);
	}
	if (owner == _local_company) {
		if (bridge) {
			AddTileNewsItem(GetEncodedString(STR_NEWS_RTS_BRIDGE_DESTROYED), NewsType::Accident, way);
		} else {
			AddNewsItem(GetEncodedString(RtsGetWayTracks(way).Any() ? STR_NEWS_RTS_RAILWAY_BROKEN : STR_NEWS_RTS_ROAD_BROKEN), NewsType::Accident, NewsStyle::Small, {NewsFlag::InColour}, way);
		}
	}
}

/**
 * Something explodes on a road, track or bridge. It breaks at the end of the tick when it took too much.
 * @param tile Any tile. Nothing happens when there is no way on it.
 * @param damage The damage.
 * @param shooter Whose explosion it is.
 * @param deliberate Did he aim at the way?
 */
void RtsDamageWay(TileIndex tile, uint damage, Owner shooter, bool deliberate)
{
	const TileIndex way = RtsGetWayTile(tile);
	if (way == INVALID_TILE || RtsIsWayBroken(way)) return;
	RtsWay &w = _rts_ways[way];
	w.tile = way;
	w.damage = static_cast<uint16_t>(std::min<uint>(UINT16_MAX, w.damage + damage));
	w.breaker = shooter;
	w.deliberate = deliberate;
}

/* ---------------------------------------------------------------------------------------------- */
/* Engineers                                                                                        */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Find the closest broken way that engineers repair without an order. They leave the ways of other companies alone,
 * and those that their own side destroyed on purpose.
 * @param owner The owner of the engineers.
 * @param x Their X in RTS units.
 * @param y Their Y in RTS units.
 * @param distance How far to look, in RTS units.
 * @return The way, or INVALID_TILE.
 */
TileIndex RtsFindWayToRepair(Owner owner, int32_t x, int32_t y, int distance)
{
	TileIndex best = INVALID_TILE;
	int64_t best_d = static_cast<int64_t>(distance) * distance;
	for (const auto &[tile, w] : _rts_ways) {
		if (!w.broken || (w.deliberate && w.breaker == owner) || RtsGetWayTile(tile) != tile) continue;
		const Point pt = RtsGetWayPoint(tile, x, y);
		const int64_t d = RtsDistanceSquared(x, y, pt.x, pt.y);
		if (d >= best_d) continue;
		const Owner way_owner = RtsGetWayOwner(tile);
		if (way_owner != owner && Company::IsValidID(way_owner)) continue;
		best = tile;
		best_d = d;
	}
	return best;
}

/**
 * An engineer works on a broken way for one tick.
 * @param way The way.
 */
void RtsAddRepairWork(TileIndex way)
{
	auto it = _rts_ways.find(way);
	if (it == _rts_ways.end() || !it->second.broken) return;
	if (it->second.work < UINT16_MAX) it->second.work++;
}

/**
 * Engineers light the fuse of a charge.
 * @param way What it destroys.
 * @param x X of the charge in RTS units.
 * @param y Y of the charge in RTS units.
 * @param owner Their owner.
 */
void RtsPlantCharge(TileIndex way, int32_t x, int32_t y, Owner owner)
{
	_rts_charges.push_back({ way, x, y, RTS_CHARGE_FUSE, owner });
	Debug(Facility::Misc, Severity::Debug1, "[rts] tick {}: {} plants a charge at {}x{}", TimerGameTick::counter, owner, TileX(way), TileY(way));
}

/**
 * A charge explodes.
 * @param charge The charge.
 */
static void RtsExplodeCharge(const RtsCharge &charge)
{
	RtsAddImpact(RtsEffectType::BigExplosion, charge.x, charge.y, 0);
	RtsPlaySound(RtsSound::BigExplosion, charge.x, charge.y, charge.owner == _local_company);
	RtsExplode(charge.x, charge.y, RTS_CHARGE_BLAST_RADIUS, RTS_CHARGE_BLAST_DAMAGE, charge.owner, CivilianID::Invalid(), nullptr);
	std::vector<SquadID> trains;
	for (Soldier *s : Soldier::Iterate()) {
		if (!s->IsVehicle() || !s->IsOnMap() || RtsDistanceSquared(s->x, s->y, charge.x, charge.y) > RTS_CHARGE_VEHICLE_RADIUS * RTS_CHARGE_VEHICLE_RADIUS) continue;
		/* Many cars of a train may be near, but it is one unit. */
		if (RtsIsTrainCar(s->type) && std::ranges::find(trains, s->squad) != trains.end()) continue;
		if (RtsIsTrainCar(s->type)) trains.push_back(s->squad);
		RtsLoseHp(s, RTS_CHARGE_VEHICLE_DAMAGE);
	}
	RtsCiviliansHearShot(charge.x, charge.y, charge.x, charge.y);
	if (RtsGetWayTile(charge.tile) == charge.tile) RtsDamageWay(charge.tile, RtsGetWayHitPoints(charge.tile), charge.owner, true);
}

/** Run the charges, and break or repair the ways. Called once per tick, after the units moved. */
void RtsWayTick()
{
	for (RtsCharge &charge : _rts_charges) {
		if (charge.fuse > 0) charge.fuse--;
		if (charge.fuse % 4 == 0) RtsMarkWayBarDirty(charge.x, charge.y);
		if (charge.fuse % RTS_FUSE_SPARK_INTERVAL == 1) RtsAddImpact(RtsEffectType::Spark, charge.x, charge.y, 0);
		if (charge.fuse == 0) RtsExplodeCharge(charge);
	}
	std::erase_if(_rts_charges, [](const RtsCharge &charge) { return charge.fuse == 0; });

	/* Collect them first: the list may change. */
	std::vector<TileIndex> breaking;
	std::vector<TileIndex> repaired;
	for (const auto &[tile, w] : _rts_ways) {
		if (w.broken ? w.work == 0 : w.damage < RTS_WAY_HP) continue;
		if (RtsGetWayTile(tile) != tile) continue;
		if (w.broken && w.work >= RtsGetWayRepairWork(tile)) repaired.push_back(tile);
		if (!w.broken && w.damage >= RtsGetWayHitPoints(tile)) breaking.push_back(tile);
	}
	for (TileIndex way : repaired) {
		Debug(Facility::Misc, Severity::Debug1, "[rts] tick {}: way at {}x{} is repaired", TimerGameTick::counter, TileX(way), TileY(way));
		_rts_ways.erase(way);
		RtsUpdateBrokenTiles();
		RtsNotifyWayChanged(way);
		RtsMarkWayDirty(way);
	}
	for (TileIndex way : breaking) RtsBreakWay(_rts_ways[way]);
}

/** Small damage is repaired by the owner. Also forget ways that do not exist any more. */
void RtsWayDailyLoop()
{
	std::erase_if(_rts_ways, [](auto &it) {
		auto &[tile, w] = it;
		if (RtsGetWayTile(tile) != tile) return true;
		if (w.broken) return false;
		w.damage = static_cast<uint16_t>(w.damage > RTS_WAY_DAILY_REPAIR ? w.damage - RTS_WAY_DAILY_REPAIR : 0);
		return w.damage == 0;
	});
	RtsUpdateBrokenTiles();
}

/**
 * A company is removed or bought.
 * @param old_owner The company that goes away.
 * @param new_owner The company that takes over, or INVALID_OWNER: then its tracks, roads and bridges are removed next.
 */
void RtsWaysChangeOwnership(Owner old_owner, Owner new_owner)
{
	std::erase_if(_rts_ways, [&](const auto &it) { return new_owner == INVALID_OWNER && RtsGetWayTile(it.first) == it.first && RtsGetWayOwner(it.first) == old_owner; });
	for (auto &[tile, w] : _rts_ways) {
		if (w.breaker == old_owner) w.breaker = new_owner;
	}
	for (RtsCharge &charge : _rts_charges) {
		if (charge.owner == old_owner) charge.owner = new_owner;
	}
	RtsUpdateBrokenTiles();
}

/** Check the loaded ways, and make the list of broken tiles. */
void RtsWaysAfterLoad()
{
	/* Keep those that do not exist any more: the server forgets them at the start of the next day too. */
	std::erase_if(_rts_ways, [](const auto &it) { return it.first >= Map::Size(); });
	std::erase_if(_rts_charges, [](const RtsCharge &charge) { return charge.tile >= Map::Size(); });
	RtsUpdateBrokenTiles();
}

/** Forget everything when another game starts. */
void RtsClearWays()
{
	_rts_ways.clear();
	_rts_charges.clear();
	_rts_broken_tiles.clear();
}

/**
 * Mix the state of the ways into the network checksum.
 * @param hash The checksum so far (FNV-1a).
 * @return The new checksum.
 */
uint32_t RtsWayChecksum(uint32_t hash)
{
	auto mix = [&hash](std::initializer_list<uint32_t> values) {
		for (uint32_t v : values) {
			for (int i = 0; i < 4; i++) {
				hash ^= (v >> (i * 8)) & 0xFF;
				hash *= 16777619U;
			}
		}
	};
	for (const auto &[tile, w] : _rts_ways) mix({ tile.base(), w.damage, w.work, w.broken, w.breaker.base(), w.deliberate });
	for (const RtsCharge &c : _rts_charges) mix({ c.tile.base(), static_cast<uint32_t>(c.x), static_cast<uint32_t>(c.y), c.fuse, c.owner.base() });
	return hash;
}
