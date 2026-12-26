/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_gui.cpp Drawing of the RTS units and their mouse controls.
 *
 * Controls (only when no build tool is active):
 *  - left click on a soldier: select its squad (Shift: add/remove);
 *  - the icon above a squad or vehicle (see rts_icons.cpp) works like the squad itself for every click;
 *  - left drag on the map: select all own squads in the box (Shift: add);
 *  - left click on empty land: clear the selection;
 *  - right click (without dragging): send the selected squads there; infantry rides on own trains and road vehicles
 *    when that is faster, unless Ctrl is pressed;
 *  - right click on an enemy soldier or vehicle: the selected squads attack it;
 *  - right click on an own armoured personnel carrier: a selected squad gets in;
 *  - U, or right click on the carrier when only it is selected: the squad inside gets out;
 *    a squad on a train or road vehicle gets out at the next stop;
 *  - left click on the flag of a town or on a military building: its window;
 *  - right click with engineers on an own building: they build or repair it;
 *  - right click with infantry on an own pillbox: the squad gets in (U: out again);
 *  - right click on an enemy building: the selected squads shoot at it;
 *  - Shift + right click on a civilian or a house: the selected squads shoot at it on purpose.
 *    Dragging with the right button still scrolls the map as usual, but only once the
 *    mouse moved a few pixels: a shaky click does not move the map and still gives the order.
 */

#include "../stdafx.h"
#include "../command_func.h"
#include "../bridge_map.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../gfx_func.h"
#include "../landscape.h"
#include "../map_func.h"
#include "../openttd.h"
#include "../palette_func.h"
#include "../rail_map.h"
#include "../road_map.h"
#include "../tile_map.h"
#include "../tilearea_type.h"
#include "../tilehighlight_type.h"
#include "../town.h"
#include "../tunnelbridge_map.h"
#include "../viewport_func.h"
#include "../window_func.h"
#include "../window_gui.h"
#include "../zoom_func.h"
#include "rts_gui.h"
#include "rts_icons.h"
#include "rts_base_gui.h"
#include "rts_building.h"
#include "rts_civilian.h"
#include "rts_combat.h"
#include "rts_town.h"
#include "rts_train.h"
#include "rts_unit.h"
#include "rts_vehicle.h"
#include "rts_ways.h"
#include "rts_cmd.h"
#include "rts_cover.h"
#include "rts_pathfind.h"
#include "rts_ride.h"
#include "rts_effects.h"
#include "rts_sprites.h"

#include "table/strings.h"

#include "../safeguards.h"

/** Size of a world pixel in viewport coordinates, as a signed number. */
static constexpr int RTS_ZB = static_cast<int>(ZOOM_BASE);

extern TileHighlightData _thd;

/** Mouse movement (in screen pixels) before a press counts as a drag instead of a click. */
static constexpr int RTS_DRAG_THRESHOLD = 4;
/**
 * Mouse movement (in screen pixels) with the right button held before it scrolls the map instead of
 * giving a move order. Larger than for the left button: the right button scrolls the map at once,
 * so the hand moving a little during a click would otherwise cancel the order.
 */
static constexpr int RTS_RIGHT_DRAG_THRESHOLD = 10;

/** The squads selected by the local player. Not part of the game state. */
static std::vector<SquadID> _rts_selection;

/** State of the left mouse button drag box. */
static struct {
	bool pending = false; ///< Left button went down on empty land.
	bool active = false; ///< The mouse moved far enough: we are dragging a box.
	Point start{}; ///< Screen position of the press.
	Point end{}; ///< Current screen position.
	Point scroll{}; ///< Position of the main viewport when the box was last drawn.
} _rts_box;

/** State of a right click that may become a move order. */
static struct {
	bool pending = false; ///< Right button is down and may become an order.
	Point start{}; ///< Screen position of the press.
	Point moved{}; ///< Mouse movement since the press, held back from the map scrolling.
} _rts_right;

/**
 * The main window, if there is one (there is none on a dedicated server).
 * @return The main window or \c nullptr.
 */
static Window *RtsGetMainWindow()
{
	return FindWindowById(WindowClass::MainWindow, 0);
}

/* ---------------------------------------------------------------------------------------------- */
/* Selection                                                                                        */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Can the local player select and order this squad?
 * @param sq The squad.
 * @return \c true if the squad belongs to the local company.
 */
static bool RtsIsOwnSquad(const Squad *sq)
{
	return sq != nullptr && sq->owner == _local_company;
}

/**
 * Colour of an owner: the company colour, brown for the militia, grey for the test enemies.
 * @param owner The owner.
 * @return The colour.
 */
Colours RtsGetOwnerColour(Owner owner)
{
	if (Company::IsValidID(owner)) return _company_colours[owner];
	if (owner == RTS_MILITIA_OWNER) return Colours::Brown;
	/* Test enemies: grey, or white if the local company is grey itself. */
	if (Company::IsValidID(_local_company) && Company::Get(_local_company)->colour == Colours::Grey) return Colours::White;
	return Colours::Grey;
}

/**
 * Palette of the uniforms of an owner, see RtsGetOwnerColour().
 * @param owner The owner.
 * @return The palette.
 */
PaletteID RtsGetOwnerPalette(Owner owner)
{
	if (Company::IsValidID(owner)) return GetCompanyPalette(owner);
	return GetColourPalette(RtsGetOwnerColour(owner));
}

/** Height of the attack marker above the centre of the attacked squad, in world pixels. */
static constexpr int RTS_ATTACK_MARKER_HEIGHT = 16;

/**
 * Position of the attack marker above a squad, in world pixels.
 * @param sq The attacked squad.
 * @return World coordinates (x, y, ground z).
 */
static std::tuple<int, int, int> RtsAttackMarkerPos(const Squad *sq)
{
	int wx = sq->x / RTS_SUBPIXELS;
	int wy = sq->y / RTS_SUBPIXELS;
	return { wx, wy, RtsGroundPixelZ(wx, wy) };
}

/**
 * Position of the attack marker above what a squad was ordered to shoot at or to blow up, in world pixels.
 * @param sq The squad.
 * @return World coordinates (x, y, ground z), or std::nullopt without such an order.
 */
static std::optional<std::tuple<int, int, int>> RtsFireMarkerPos(const Squad *sq)
{
	const Civilian *c = Civilian::GetIfValid(sq->fire_civ);
	if (c != nullptr && c->IsVisible()) {
		int wx = c->WorldX();
		int wy = c->WorldY();
		return std::make_tuple(wx, wy, RtsGroundPixelZ(wx, wy));
	}
	if (const RtsBuilding *b = RtsGetBuildingAt(sq->fire_tile); b != nullptr) {
		const Point centre = b->GetCentre();
		return std::make_tuple(centre.x / RTS_SUBPIXELS, centre.y / RTS_SUBPIXELS, GetTileMaxPixelZ(b->tile) + 8);
	}
	if (sq->fire_tile != INVALID_TILE && sq->fire_tile < Map::Size() && IsTileType(sq->fire_tile, TileType::House)) {
		/* Above the house: higher, so it is not hidden by the building. */
		int wx = TileX(sq->fire_tile) * TILE_SIZE + TILE_SIZE / 2;
		int wy = TileY(sq->fire_tile) * TILE_SIZE + TILE_SIZE / 2;
		return std::make_tuple(wx, wy, GetSlopePixelZ(wx, wy) + 16);
	}
	if (const TileIndex way = sq->fire_tile != INVALID_TILE ? sq->fire_tile : sq->way; way != INVALID_TILE && !sq->way_repair && RtsGetWayTile(way) == way) {
		const Point centre = RtsGetWayCentre(way);
		const int wx = centre.x / RTS_SUBPIXELS;
		const int wy = centre.y / RTS_SUBPIXELS;
		return std::make_tuple(wx, wy, RtsIsBridgeWay(way) ? GetBridgePixelHeight(way) : RtsGroundPixelZ(wx, wy));
	}
	return std::nullopt;
}

/**
 * Redraw the flag at a destination or rally point.
 * @param tile The tile, or INVALID_TILE.
 */
void RtsMarkRallyDirty(TileIndex tile)
{
	if (tile >= Map::Size()) return;
	int wx = TileX(tile) * TILE_SIZE + TILE_SIZE / 2;
	int wy = TileY(tile) * TILE_SIZE + TILE_SIZE / 2;
	Point pt = RemapCoords(wx, wy, RtsGroundPixelZ(wx, wy));
	MarkAllViewportsDirty(pt.x - 4 * RTS_ZB, pt.y - 14 * RTS_ZB, pt.x + 10 * RTS_ZB, pt.y + 4 * RTS_ZB);
}

/** Height of the bars of engineers and charges above the ground, in world pixels. */
static constexpr int RTS_WAY_BAR_HEIGHT = 20;

/**
 * Redraw the bar of engineers who work on a road, track or bridge, or of their charge.
 * @param x X in RTS units.
 * @param y Y in RTS units.
 */
void RtsMarkWayBarDirty(int32_t x, int32_t y)
{
	const int wx = x / RTS_SUBPIXELS;
	const int wy = y / RTS_SUBPIXELS;
	const Point pt = RemapCoords(wx, wy, RtsGroundPixelZ(wx, wy) + RTS_WAY_BAR_HEIGHT);
	MarkAllViewportsDirty(pt.x - 14 * RTS_ZB, pt.y - 2 * RTS_ZB, pt.x + 14 * RTS_ZB, pt.y + 4 * RTS_ZB);
}

/**
 * Redraw the destination flag and the attack marker of a squad.
 * @param sq The squad.
 */
static void RtsMarkDestDirty(const Squad *sq)
{
	RtsMarkRallyDirty(sq->GetOrderTile());
	const Squad *target = Squad::GetIfValid(sq->target);
	if (target != nullptr) {
		auto [wx, wy, wz] = RtsAttackMarkerPos(target);
		Point pt = RemapCoords(wx, wy, wz + RTS_ATTACK_MARKER_HEIGHT);
		MarkAllViewportsDirty(pt.x - 8 * RTS_ZB, pt.y - 8 * RTS_ZB, pt.x + 8 * RTS_ZB, pt.y + 8 * RTS_ZB);
	}
	auto fire = RtsFireMarkerPos(sq);
	if (fire.has_value()) {
		auto [wx, wy, wz] = *fire;
		Point pt = RemapCoords(wx, wy, wz + RTS_ATTACK_MARKER_HEIGHT);
		MarkAllViewportsDirty(pt.x - 8 * RTS_ZB, pt.y - 8 * RTS_ZB, pt.x + 8 * RTS_ZB, pt.y + 8 * RTS_ZB);
	}
}

/**
 * Redraw everything of a squad that depends on the selection.
 * @param sq The squad.
 */
static void RtsMarkSquadSelectionDirty(const Squad *sq)
{
	sq->MarkDirty();
	RtsMarkDestDirty(sq);
}

/**
 * Forget a squad in the selection. Called when a squad is deleted, so it must not touch the pools.
 * @param squad_id The squad.
 */
void RtsDeselectSquad(SquadID squad_id)
{
	std::erase(_rts_selection, squad_id);
}

/**
 * Is the squad selected by the local player?
 * @param squad_id The squad.
 * @return \c true if selected.
 */
bool RtsIsSquadSelected(SquadID squad_id)
{
	return std::ranges::find(_rts_selection, squad_id) != _rts_selection.end();
}

/** Clear the selection of the local player. */
static void RtsClearSelection()
{
	for (SquadID id : _rts_selection) {
		const Squad *sq = Squad::GetIfValid(id);
		if (sq != nullptr) RtsMarkSquadSelectionDirty(sq);
	}
	_rts_selection.clear();
}

/**
 * Add a squad to the selection.
 * @param sq The squad.
 */
static void RtsSelect(const Squad *sq)
{
	if (RtsIsSquadSelected(sq->index)) return;
	_rts_selection.push_back(sq->index);
	RtsMarkSquadSelectionDirty(sq);
}

/**
 * Remove a squad from the selection.
 * @param sq The squad.
 */
static void RtsUnselect(const Squad *sq)
{
	RtsDeselectSquad(sq->index);
	RtsMarkSquadSelectionDirty(sq);
}

/**
 * The order or destination of a squad changes: redraw its destination flag.
 * Call it both before and after the change.
 * @param sq The squad.
 */
void RtsOnSquadOrderChanged(const Squad *sq)
{
	if (RtsIsSquadSelected(sq->index)) RtsMarkDestDirty(sq);
}

/* ---------------------------------------------------------------------------------------------- */
/* Drawing                                                                                          */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Add the trenches to a part of a viewport that is being drawn: pits along the trench line.
 * @param l Left of the area, in viewport coordinates.
 * @param t Top of the area.
 * @param r Right of the area.
 * @param b Bottom of the area.
 */
static void RtsAddTrenchesToViewport(int l, int t, int r, int b)
{
	/* The pits appear from the middle of the trench outwards while it is dug. */
	static const uint pit_order[RTS_TRENCH_PITS] = { 3, 4, 2, 5, 1, 6, 0, 7 };
	/* Flat boxes just below the ground: under soldiers and trees, all pits above all banks. */
	static const SpriteBounds bank_bounds{{-2, -2, -2}, {4, 4, 1}, {2, 2, 2}};
	static const SpriteBounds pit_bounds{{-2, -2, -1}, {4, 4, 1}, {2, 2, 1}};

	for (const auto &[tile, trench] : _rts_trenches) {
		const int cx = TileX(tile) * TILE_SIZE + TILE_SIZE / 2;
		const int cy = TileY(tile) * TILE_SIZE + TILE_SIZE / 2;
		const Point pt = RemapCoords(cx, cy, GetSlopePixelZ(cx, cy));
		if (pt.x + 40 * RTS_ZB < l || pt.x - 40 * RTS_ZB > r || pt.y + 24 * RTS_ZB < t || pt.y - 24 * RTS_ZB > b) continue;

		const uint shown = RtsTrenchPitsShown(trench);
		for (uint i = 0; i < shown; i++) {
			const Point p = RtsTrenchPoint(tile, trench.facing, pit_order[i], RTS_TRENCH_PITS);
			const int wx = p.x / RTS_SUBPIXELS;
			const int wy = p.y / RTS_SUBPIXELS;
			AddSortableSpriteToDraw(SPR_RTS_TRENCH_BANK, PAL_NONE, wx, wy, GetSlopePixelZ(wx, wy), bank_bounds);
			AddSortableSpriteToDraw(SPR_RTS_TRENCH_PIT, PAL_NONE, wx, wy, GetSlopePixelZ(wx, wy), pit_bounds);
		}
	}
}

/** The box of vehicles for sorting: a bit smaller than the picture, so it sorts well against people next to it. */
static const SpriteBounds _rts_vehicle_bounds{{-4, -4, 0}, {8, 8, 8}, {4, 4, 0}};

/**
 * Add the burnt out vehicles to a part of a viewport that is being drawn.
 * @param l Left of the area, in viewport coordinates.
 * @param t Top of the area.
 * @param r Right of the area.
 * @param b Bottom of the area.
 */
static void RtsAddWrecksToViewport(int l, int t, int r, int b)
{
	for (const RtsWreck &w : _rts_wrecks) {
		const int32_t height = RtsGroundHeight(w.x, w.y);
		const Point pt = RtsToScreen(w.x, w.y, height);
		if (pt.x + 22 * RTS_ZB < l || pt.x - 22 * RTS_ZB > r || pt.y + 14 * RTS_ZB < t || pt.y - 30 * RTS_ZB > b) continue;
		StartSpriteCombine();
		AddSortableSpriteToDraw(SPR_RTS_WRECK + RtsVehicleSprite(w.type, w.direction), PAL_NONE, w.x / RTS_SUBPIXELS, w.y / RTS_SUBPIXELS, height / RTS_SUBPIXELS, _rts_vehicle_bounds);
		if (w.IsBurning()) {
			/* The wrecks do not burn in step. */
			const uint frame = (w.life / RTS_WRECK_FIRE_FRAME_TICKS + w.x / RTS_SUBPIXELS) % RTS_FIRE_FRAMES;
			AddSortableSpriteToDraw(SPR_RTS_FIRE + RTS_FIRE_FRAMES - 1 - frame, PAL_NONE, w.x / RTS_SUBPIXELS, w.y / RTS_SUBPIXELS, height / RTS_SUBPIXELS, _rts_vehicle_bounds);
		}
		EndSpriteCombine();
	}
}

/**
 * Add the crew of a towed gun to a viewport that is being drawn: it pushes the gun, digs it in, or stands behind it.
 * The soldiers are only a picture, the gun is one unit.
 * @param v The gun.
 * @param pal Palette of its owner.
 * @param shift Exact position of the gun, relative to its whole world pixel, in viewport coordinates.
 * @param behind Add those behind the gun as seen on the screen, or those in front of it?
 */
static void RtsAddGunCrewToViewport(const Soldier *v, PaletteID pal, const Point &shift, bool behind)
{
	const uint deploy_ticks = RtsGetVehicleInfo(v->type).deploy_ticks;
	const bool busy = v->deploy > 0 && v->deploy < deploy_ticks;
	for (const Point &spot : RtsGetGunCrew(v)) {
		if ((spot.x + spot.y < 0) != behind) continue;
		SpriteID image = SPR_RTS_SOLDIER + (to_underlying(RtsWeapon::Engineer) * 8 + to_underlying(v->direction)) * RTS_SOLDIER_FRAMES;
		if (busy) {
			image = SPR_RTS_DIGGER + to_underlying(v->direction) * RTS_DIGGER_FRAMES + ((v->deploy + (spot.x & 0xFF)) / 7) % RTS_DIGGER_FRAMES;
		} else if (v->moving) {
			image += 1 + (v->anim / 3 + (spot.x & 3)) % RTS_SOLDIER_WALK_FRAMES;
		}
		const Point offset = RtsToScreen(spot.x, spot.y, 0);
		AddSortableSpriteToDrawShifted(image, pal, v->WorldX(), v->WorldY(), v->z, _rts_vehicle_bounds, { shift.x + offset.x, shift.y + offset.y });
	}
}

/**
 * Add a vehicle to a viewport that is being drawn: the hull and the turret on it.
 * @param v The vehicle.
 * @param sq Its squad.
 */
static void RtsAddVehicleToViewport(const Soldier *v, const Squad *sq)
{
	const PaletteID pal = RtsGetOwnerPalette(sq->owner);
	const int wx = v->WorldX();
	const int wy = v->WorldY();
	const Point base = RemapCoords(wx, wy, v->z);
	const Point shift = { v->screen.x - base.x, v->screen.y - base.y };

	/* The cars of a train are drawn by OpenTTD, see RtsGetCarImage(). Only the ring is missing, flat on the ground. */
	if (RtsIsTrainCar(v->type)) {
		static const SpriteBounds ring_bounds{{-3, -3, -1}, {6, 6, 1}, {3, 3, 1}};
		if (RtsIsOwnSquad(sq) && RtsIsSquadSelected(sq->index)) AddSortableSpriteToDrawShifted(SPR_RTS_VEHICLE_RING, PAL_NONE, wx, wy, v->z, ring_bounds, shift);
		return;
	}

	/* A gun has two pictures instead of a hull and a turret: on the way, and ready to fire. */
	const uint deploy_ticks = RtsGetVehicleInfo(v->type).deploy_ticks;
	if (deploy_ticks > 0) {
		const SpriteID image = (v->deploy * 2 >= deploy_ticks ? SPR_RTS_TURRET : SPR_RTS_HULL) + RtsVehicleSprite(v->type, v->direction);
		StartSpriteCombine();
		if (RtsIsOwnSquad(sq) && RtsIsSquadSelected(sq->index)) AddSortableSpriteToDrawShifted(SPR_RTS_VEHICLE_RING, PAL_NONE, wx, wy, v->z, _rts_vehicle_bounds, shift);
		if (v->type == RtsUnitType::FieldGun) RtsAddGunCrewToViewport(v, pal, shift, true);
		AddSortableSpriteToDrawShifted(image, pal, wx, wy, v->z, _rts_vehicle_bounds, shift);
		if (v->type == RtsUnitType::FieldGun) RtsAddGunCrewToViewport(v, pal, shift, false);
		EndSpriteCombine();
		return;
	}

	/* The turret does not sit in the middle of every hull. */
	const Point hull = RtsDirectionVector(v->direction);
	const int offset = RtsGetVehicleInfo(v->type).turret_offset;
	const Point turret = RtsToScreen(hull.x * offset / 256, hull.y * offset / 256, 0);

	StartSpriteCombine();
	if (RtsIsOwnSquad(sq) && RtsIsSquadSelected(sq->index)) AddSortableSpriteToDrawShifted(SPR_RTS_VEHICLE_RING, PAL_NONE, wx, wy, v->z, _rts_vehicle_bounds, shift);
	AddSortableSpriteToDrawShifted(SPR_RTS_HULL + RtsVehicleSprite(v->type, v->direction), pal, wx, wy, v->z, _rts_vehicle_bounds, shift);
	AddSortableSpriteToDrawShifted(SPR_RTS_TURRET + RtsVehicleSprite(v->type, v->turret), pal, wx, wy, v->z, _rts_vehicle_bounds, { shift.x + turret.x, shift.y + turret.y });
	EndSpriteCombine();
}

/**
 * Add the military buildings to a part of a viewport that is being drawn.
 * @param l Left of the area, in viewport coordinates.
 * @param t Top of the area.
 * @param r Right of the area.
 * @param b Bottom of the area.
 */
static void RtsAddBuildingsToViewport(int l, int t, int r, int b)
{
	for (const RtsBuilding *building : RtsBuilding::Iterate()) {
		const RtsBuildingInfo &bi = building->GetInfo();
		const int wx = TileX(building->tile) * TILE_SIZE;
		const int wy = TileY(building->tile) * TILE_SIZE;
		const int wz = GetTileMaxPixelZ(building->tile);
		const uint8_t size = bi.size * TILE_SIZE;
		const Point pt = RemapCoords(wx, wy, wz);
		if (pt.x + (2 * size + 4) * RTS_ZB < l || pt.x - (2 * size + 4) * RTS_ZB > r || pt.y + (2 * size + 4) * RTS_ZB < t || pt.y - (bi.height + 12) * RTS_ZB > b) continue;

		const uint stage = building->IsFinished() ? 2 : (building->work * 2 / bi.work);
		const SpriteBounds bounds{{0, 0, 0}, {size, size, bi.height}, {0, 0, 0}};
		AddSortableSpriteToDraw(SPR_RTS_BUILDING + to_underlying(building->type) * RTS_BUILDING_STAGES + stage, RtsGetOwnerPalette(building->GetOwner()), wx, wy, wz, bounds);
	}
}

/**
 * Add the craters and the ruins of bridges to a part of a viewport that is being drawn.
 * @param l Left of the area, in viewport coordinates.
 * @param t Top of the area.
 * @param r Right of the area.
 * @param b Bottom of the area.
 */
static void RtsAddRuinsToViewport(int l, int t, int r, int b)
{
	/* Flat boxes: craters just below the ground like the trenches, the rubble of the bridges on it. */
	static const SpriteBounds crater_bounds{{-7, -7, -1}, {14, 14, 1}, {7, 7, 1}};
	static const SpriteBounds rubble_bounds{{-6, -6, 0}, {12, 12, 4}, {6, 6, 0}};

	auto add = [&](RtsRuinSprite sprite, TileIndex tile, const SpriteBounds &bounds) {
		const int wx = TileX(tile) * TILE_SIZE + TILE_SIZE / 2;
		const int wy = TileY(tile) * TILE_SIZE + TILE_SIZE / 2;
		const int wz = RtsGroundPixelZ(wx, wy);
		const Point pt = RemapCoords(wx, wy, wz);
		if (pt.x + 40 * RTS_ZB < l || pt.x - 40 * RTS_ZB > r || pt.y + 24 * RTS_ZB < t || pt.y - 32 * RTS_ZB > b) return;
		AddSortableSpriteToDraw(SPR_RTS_RUIN + to_underlying(sprite), PAL_NONE, wx, wy, wz, bounds);
	};

	for (const auto &[tile, w] : _rts_ways) {
		if (!w.broken) continue;
		if (!RtsIsBridgeWay(tile)) {
			TrackBits tracks{};
			if (IsTileType(tile, TileType::Railway)) tracks = GetTrackBits(tile);
			if (IsLevelCrossingTile(tile)) tracks = GetCrossingRailTrack(tile);
			RtsRuinSprite sprite = RtsRuinSprite::Crater;
			if (tracks == Track::X) sprite = RtsRuinSprite::RailCraterX;
			if (tracks == Track::Y) sprite = RtsRuinSprite::RailCraterY;
			add(sprite, tile, crater_bounds);
			continue;
		}
		const TileIndex end = GetOtherBridgeEnd(tile);
		for (TileIndex t : TileArea(tile, end)) {
			const bool water = t != tile && t != end && IsTileType(t, TileType::Water);
			static const std::array<RtsRuinSprite, 3> debris = { RtsRuinSprite::Debris1, RtsRuinSprite::Debris2, RtsRuinSprite::Debris3 };
			add(water ? debris[(TileX(t) + TileY(t)) % debris.size()] : RtsRuinSprite::Rubble, t, rubble_bounds);
		}
	}
}

/**
 * Add the RTS units to a part of a viewport that is being drawn.
 * @param dpi Area being drawn, in viewport coordinates.
 */
void RtsViewportAddUnits(const DrawPixelInfo *dpi)
{
	const int l = dpi->left;
	const int t = dpi->top;
	const int r = dpi->left + dpi->width;
	const int b = dpi->top + dpi->height;

	if (!_rts_ways.empty()) RtsAddRuinsToViewport(l, t, r, b);
	if (!_rts_trenches.empty()) RtsAddTrenchesToViewport(l, t, r, b);
	if (!_rts_wrecks.empty()) RtsAddWrecksToViewport(l, t, r, b);
	RtsAddBuildingsToViewport(l, t, r, b);

	/* The box is one world pixel behind the soldier, so it sorts well against buildings. */
	static const SpriteBounds bounds{{-1, -1, 0}, {2, 2, 10}, {1, 1, 0}};

	for (const Civilian *c : Civilian::Iterate()) {
		if (!c->IsVisible()) continue;
		if (c->coord.right < l || c->coord.left > r || c->coord.bottom < t || c->coord.top > b) continue;

		uint frame = 0;
		if (c->moving) {
			frame = c->state == CivilianState::Fleeing
				? RTS_CIVILIAN_RUN_FRAME + (c->anim * 2 / 3) % RTS_CIVILIAN_WALK_FRAMES
				: 1 + (c->anim * 2 / 5) % RTS_CIVILIAN_WALK_FRAMES;
		}
		SpriteID image = SPR_RTS_CIVILIAN + (RtsGetCivilianBody(c->look) * 8 + to_underlying(c->direction)) * RTS_CIVILIAN_FRAMES + frame;
		int wx = c->WorldX();
		int wy = c->WorldY();
		Point base = RemapCoords(wx, wy, c->z);
		Point shift = { c->screen.x - base.x, c->screen.y - base.y };
		AddSortableSpriteToDrawShifted(image, RtsGetCivilianPalette(c->look), wx, wy, c->z, bounds, shift);
	}

	for (const Soldier *s : Soldier::Iterate()) {
		if (s->aboard || s->in_bunker || s->coord.right < l || s->coord.left > r || s->coord.bottom < t || s->coord.top > b) continue;

		const Squad *sq = Squad::GetIfValid(s->squad);
		if (sq == nullptr) continue;
		if (s->IsVehicle()) {
			RtsAddVehicleToViewport(s, sq);
			continue;
		}

		uint frame = s->moving ? 1 + (s->anim / 2) % RTS_SOLDIER_WALK_FRAMES : 0;
		Direction dir = s->direction;
		if (s->fire_anim > 0) {
			/* Shooting: flash first, then aiming for a moment. */
			frame = s->fire_anim > 3 ? RTS_SOLDIER_FIRE_FRAME : RTS_SOLDIER_AIM_FRAME;
			dir = s->aim_dir;
		}
		SpriteID image = SPR_RTS_SOLDIER + (to_underlying(sq->weapon) * 8 + to_underlying(dir)) * RTS_SOLDIER_FRAMES + frame;
		if (s->digging && s->fire_anim == 0) {
			image = SPR_RTS_DIGGER + to_underlying(dir) * RTS_DIGGER_FRAMES + (s->anim / 7) % RTS_DIGGER_FRAMES;
		}
		PaletteID pal = RtsGetOwnerPalette(sq->owner);
		int wx = s->WorldX();
		int wy = s->WorldY();

		/* Sort at the whole world pixel, but draw at the exact position, so walking looks smooth. */
		Point base = RemapCoords(wx, wy, s->z);
		Point shift = { s->screen.x - base.x, s->screen.y - base.y };

		/* In a trench: the soldier stands a bit lower, behind the earth thrown up in front of him. */
		const bool in_trench = RtsIsInTrench(s->x, s->y);
		const bool selected = RtsIsOwnSquad(sq) && RtsIsSquadSelected(sq->index);
		if (selected || in_trench) {
			StartSpriteCombine();
			if (selected) AddSortableSpriteToDrawShifted(SPR_RTS_SELECTION_RING, PAL_NONE, wx, wy, s->z, bounds, shift);
			if (in_trench) {
				AddSortableSpriteToDrawShifted(image, pal, wx, wy, s->z, bounds, { shift.x, shift.y + 2 * RTS_ZB });
				AddSortableSpriteToDrawShifted(SPR_RTS_TRENCH_PARAPET, PAL_NONE, wx, wy, s->z, bounds, shift);
			} else {
				AddSortableSpriteToDrawShifted(image, pal, wx, wy, s->z, bounds, shift);
			}
			EndSpriteCombine();
		} else {
			AddSortableSpriteToDrawShifted(image, pal, wx, wy, s->z, bounds, shift);
		}
	}

	/* Destination flags of the selected squads that are on their way. */
	static const SpriteBounds flag_bounds{{0, 0, 0}, {1, 1, 10}, {}};
	auto add_flag = [&](TileIndex tile) {
		int wx = TileX(tile) * TILE_SIZE + TILE_SIZE / 2;
		int wy = TileY(tile) * TILE_SIZE + TILE_SIZE / 2;
		int wz = RtsGroundPixelZ(wx, wy);
		Point pt = RemapCoords(wx, wy, wz);
		if (pt.x + 10 * RTS_ZB < l || pt.x - 4 * RTS_ZB > r || pt.y + 4 * RTS_ZB < t || pt.y - 14 * RTS_ZB > b) return;
		AddSortableSpriteToDraw(SPR_RTS_DEST_FLAG, RtsGetOwnerPalette(_local_company), wx, wy, wz, flag_bounds);
	};
	for (SquadID id : _rts_selection) {
		const Squad *sq = Squad::GetIfValid(id);
		if (RtsIsOwnSquad(sq) && sq->GetOrderTile() != INVALID_TILE) add_flag(sq->GetOrderTile());
	}
	/* And the rally points of the places whose windows are open. */
	for (TileIndex tile : RtsGetShownRallyPoints()) add_flag(tile);

	/* Markers above the squads, civilians and houses that the selected squads attack. */
	static const SpriteBounds marker_bounds{{0, 0, RTS_ATTACK_MARKER_HEIGHT}, {1, 1, 1}, {}};
	for (SquadID id : _rts_selection) {
		const Squad *sq = Squad::GetIfValid(id);
		if (!RtsIsOwnSquad(sq)) continue;
		std::optional<std::tuple<int, int, int>> pos;
		const Squad *target = Squad::GetIfValid(sq->target);
		if (target != nullptr) {
			pos = RtsAttackMarkerPos(target);
		} else {
			pos = RtsFireMarkerPos(sq);
		}
		if (!pos.has_value()) continue;

		auto [wx, wy, wz] = *pos;
		Point pt = RemapCoords(wx, wy, wz + RTS_ATTACK_MARKER_HEIGHT);
		if (pt.x + 8 * RTS_ZB < l || pt.x - 8 * RTS_ZB > r || pt.y + 8 * RTS_ZB < t || pt.y - 8 * RTS_ZB > b) continue;
		AddSortableSpriteToDraw(SPR_RTS_ATTACK_MARKER, PAL_NONE, wx, wy, wz, marker_bounds);
	}

	RtsEffectsAddToViewport(dpi);
}

/**
 * Screen rectangle of the drag box.
 * @return The rectangle, with left <= right and top <= bottom.
 */
static Rect RtsGetBoxRect()
{
	return {
		std::min(_rts_box.start.x, _rts_box.end.x), std::min(_rts_box.start.y, _rts_box.end.y),
		std::max(_rts_box.start.x, _rts_box.end.x), std::max(_rts_box.start.y, _rts_box.end.y)
	};
}

/** Redraw the screen area of the drag box. */
static void RtsMarkBoxDirty()
{
	Rect rect = RtsGetBoxRect();
	AddDirtyBlock(rect.left - 1, rect.top - 1, rect.right + 2, rect.bottom + 2);
}

/**
 * Draw the health bars of the hurt soldiers on top of a viewport, in screen coordinates.
 * @param vp The viewport being drawn.
 */
static void RtsDrawHealthBars(const Viewport &vp)
{
	/* Too small to read when zoomed out far. */
	if (vp.zoom > ZoomLevel::Out2x) return;

	const int height = std::max(1, UnScaleByZoom(RTS_ZB, vp.zoom));
	for (const Soldier *s : Soldier::Iterate()) {
		if (RtsIsTrainCar(s->type) && s->type != RtsUnitType::Train) continue; // The bar of the whole train is above the locomotive.
		const uint max_hp = RtsGetMaxHp(s);
		if (s->hp >= max_hp || !s->IsOnMap() || s->in_bunker) continue;
		const int width = UnScaleByZoom((s->type == RtsUnitType::Train ? 30 : (s->IsVehicle() ? 18 : 8)) * RTS_ZB, vp.zoom);
		const int above = (s->IsVehicle() ? 21 : 14) * RTS_ZB;
		const Point &pt = s->screen;
		if (pt.x < vp.virtual_left - 8 * RTS_ZB || pt.x > vp.virtual_left + vp.virtual_width + 8 * RTS_ZB ||
				pt.y < vp.virtual_top || pt.y - above > vp.virtual_top + vp.virtual_height) continue;

		int left = UnScaleByZoom(pt.x - vp.virtual_left, vp.zoom) + vp.left - width / 2;
		int top = UnScaleByZoom(pt.y - above - vp.virtual_top, vp.zoom) + vp.top;
		int filled = std::max(1, width * s->hp / static_cast<int>(max_hp));
		PixelColour colour = s->hp > max_hp / 2 ? PC_GREEN : (s->hp > max_hp / 4 ? PC_YELLOW : PC_RED);
		GfxFillRect(left - 1, top - 1, left + width, top + height, PC_BLACK);
		GfxFillRect(left, top, left + filled - 1, top + height - 1, colour);
	}
}

/**
 * Where the marks above a military building start.
 * @param b The building.
 * @return The point in viewport coordinates: the middle of the building, at the height of its roof.
 */
static Point RtsAboveBuilding(const RtsBuilding *b)
{
	const Point centre = b->GetCentre();
	return RemapCoords(centre.x / RTS_SUBPIXELS, centre.y / RTS_SUBPIXELS, GetTileMaxPixelZ(b->tile) + b->GetInfo().height);
}

/**
 * Draw a bar on top of a viewport.
 * @param vp The viewport being drawn.
 * @param pt The middle of the bar in viewport coordinates.
 * @param size Width of the bar in world pixels.
 * @param part How much of the bar is filled.
 * @param full What a full bar stands for.
 * @param colour Colour of the filled part.
 */
void RtsDrawBar(const Viewport &vp, const Point &pt, int size, uint part, uint full, PixelColour colour)
{
	if (pt.x < vp.virtual_left - size * RTS_ZB || pt.x > vp.virtual_left + vp.virtual_width + size * RTS_ZB ||
			pt.y < vp.virtual_top || pt.y > vp.virtual_top + vp.virtual_height) return;
	const int width = UnScaleByZoom(size * RTS_ZB, vp.zoom);
	const int height = std::max(1, UnScaleByZoom(2 * RTS_ZB, vp.zoom));
	const int left = UnScaleByZoom(pt.x - vp.virtual_left, vp.zoom) + vp.left - width / 2;
	const int top = UnScaleByZoom(pt.y - vp.virtual_top, vp.zoom) + vp.top;
	const int filled = std::max(1, static_cast<int>(static_cast<uint64_t>(width) * std::min(part, full) / full));
	GfxFillRect(left - 1, top - 1, left + width, top + height, PC_BLACK);
	GfxFillRect(left, top, left + filled - 1, top + height - 1, colour);
}

/**
 * Draw the flags of the towns above their names. The flags of neutral towns are white.
 * @param vp The viewport being drawn.
 */
static void RtsDrawTownFlags(const Viewport &vp)
{
	if (vp.zoom > ZoomLevel::Out8x) return;

	for (const auto &[town, state] : _rts_towns) {
		if (!Town::IsValidID(town)) continue;
		const Point pt = RtsGetFlagPoint(town);
		if (pt.x + 20 * RTS_ZB < vp.virtual_left || pt.x - 4 * RTS_ZB > vp.virtual_left + vp.virtual_width ||
				pt.y + 4 * RTS_ZB < vp.virtual_top || pt.y - 34 * RTS_ZB > vp.virtual_top + vp.virtual_height) continue;
		DrawSprite(SPR_RTS_TOWN_FLAG, state.IsNeutral() ? GetColourPalette(Colours::White) : RtsGetOwnerPalette(state.owner),
			UnScaleByZoom(pt.x - vp.virtual_left, vp.zoom) + vp.left, UnScaleByZoom(pt.y - vp.virtual_top, vp.zoom) + vp.top, nullptr, vp.zoom);
	}
}

/**
 * Draw the state of the buildings and towns: construction or damage, the unit in training of own places, captures.
 * @param vp The viewport being drawn.
 */
static void RtsDrawPlaceBars(const Viewport &vp)
{
	if (vp.zoom > ZoomLevel::Out4x) return;

	for (const RtsBuilding *b : RtsBuilding::Iterate()) {
		const RtsBuildingInfo &bi = b->GetInfo();
		const Point pt = RtsAboveBuilding(b);
		const int size = bi.size * 14;
		if (!b->IsFinished()) {
			RtsDrawBar(vp, { pt.x, pt.y - 4 * RTS_ZB }, size, b->work, bi.work, PC_YELLOW);
		} else if (b->GetOwner() == _local_company && !b->queue.empty()) {
			RtsDrawBar(vp, { pt.x, pt.y - 4 * RTS_ZB }, size, b->progress, b->queue.front().GetTicks(), PC_LIGHT_BLUE);
		}
		/* A site always has few hit points: only show when it was hit. */
		if (b->IsFinished() && b->hp < bi.hp) RtsDrawBar(vp, { pt.x, pt.y - 8 * RTS_ZB }, size, b->hp, bi.hp, b->hp > bi.hp / 2 ? PC_GREEN : (b->hp > bi.hp / 4 ? PC_YELLOW : PC_RED));
	}

	for (const auto &[town, t] : _rts_towns) {
		if (!Town::IsValidID(town)) continue;
		Point pt = RtsGetFlagPoint(town);
		pt.x += 8 * RTS_ZB;
		if (t.progress_capture > 0 && Company::IsValidID(t.captor)) {
			RtsDrawBar(vp, { pt.x, pt.y - 38 * RTS_ZB }, 28, t.progress_capture, RTS_CAPTURE_WORK, GetColourGradient(_company_colours[t.captor], Shade::Light));
		}
		if (t.owner == _local_company && !t.queue.empty()) {
			RtsDrawBar(vp, { pt.x, pt.y - 34 * RTS_ZB }, 28, t.progress, t.queue.front().GetTicks(), PC_LIGHT_BLUE);
		}
	}
}

/**
 * Draw the work of own engineers on roads, tracks and bridges, and the burning fuses of all charges.
 * @param vp The viewport being drawn.
 */
static void RtsDrawWayBars(const Viewport &vp)
{
	if (vp.zoom > ZoomLevel::Out4x) return;

	auto draw = [&vp](int32_t x, int32_t y, uint part, uint full, PixelColour colour) {
		const int wx = x / RTS_SUBPIXELS;
		const int wy = y / RTS_SUBPIXELS;
		RtsDrawBar(vp, RemapCoords(wx, wy, RtsGroundPixelZ(wx, wy) + RTS_WAY_BAR_HEIGHT), 24, part, full, colour);
	};
	for (const Squad *sq : Squad::Iterate()) {
		if (sq->owner != _local_company || sq->way == INVALID_TILE || sq->state != SquadState::Idle || RtsGetWayTile(sq->way) != sq->way) continue;
		if (!sq->way_repair) {
			if (sq->way_work > 0) draw(sq->x, sq->y, sq->way_work, RtsGetDemolitionWork(sq->way), PC_YELLOW);
		} else if (auto it = _rts_ways.find(sq->way); it != _rts_ways.end() && it->second.work > 0) {
			draw(sq->x, sq->y, it->second.work, RtsGetWayRepairWork(sq->way), PC_YELLOW);
		}
	}
	for (const RtsCharge &charge : _rts_charges) draw(charge.x, charge.y, charge.fuse, RTS_CHARGE_FUSE, PC_RED);
}

/**
 * Draw the passengers of the carriers and the garrisons of the pillboxes of the local company: a white pip per soldier
 * above the vehicle or building.
 * @param vp The viewport being drawn.
 */
static void RtsDrawPassengers(const Viewport &vp)
{
	if (vp.zoom > ZoomLevel::Out2x) return;

	constexpr int PER_ROW = 6;
	const int pip = std::max(1, UnScaleByZoom(2 * RTS_ZB, vp.zoom));
	const int gap = std::max(1, UnScaleByZoom(RTS_ZB, vp.zoom));
	for (const Squad *sq : Squad::Iterate()) {
		if (!RtsIsOwnSquad(sq)) continue;
		Point pt;
		if (const RtsBuilding *b = RtsBuilding::GetIfValid(sq->bunker); b != nullptr) {
			pt = RtsAboveBuilding(b);
			pt.y += 14 * RTS_ZB;
		} else {
			if (!sq->IsAboard()) continue;
			const Squad *c = Squad::GetIfValid(sq->carrier);
			if (c == nullptr || c->soldiers.empty()) continue;
			pt = RtsGetCarrierPart(c, sq)->screen;
		}
		if (pt.x < vp.virtual_left - 24 * RTS_ZB || pt.x > vp.virtual_left + vp.virtual_width + 24 * RTS_ZB ||
				pt.y < vp.virtual_top || pt.y - 32 * RTS_ZB > vp.virtual_top + vp.virtual_height) continue;

		const int count = static_cast<int>(sq->soldiers.size());
		for (int i = 0; i < count; i++) {
			const int row = i / PER_ROW;
			const int in_row = std::min(PER_ROW, count - row * PER_ROW);
			const int left = UnScaleByZoom(pt.x - vp.virtual_left, vp.zoom) + vp.left - (in_row * (pip + gap) - gap) / 2 + (i % PER_ROW) * (pip + gap);
			const int top = UnScaleByZoom(pt.y - 25 * RTS_ZB - vp.virtual_top, vp.zoom) + vp.top - row * (pip + gap);
			GfxFillRect(left - 1, top - 1, left + pip, top + pip, PC_BLACK);
			GfxFillRect(left, top, left + pip - 1, top + pip - 1, sq->IsInBunker() && RtsIsSquadSelected(sq->index) ? PC_YELLOW : PC_WHITE);
		}
	}
}

/**
 * Draw the cover of the soldiers of the selected squads: one to three white pips above the head
 * (trees, building, trench), against the enemy the squad fights or, without one, the direction it looks.
 * @param vp The viewport being drawn.
 */
static void RtsDrawCoverMarks(const Viewport &vp)
{
	if (vp.zoom > ZoomLevel::Out2x) return;

	const int pip = std::max(1, UnScaleByZoom(2 * RTS_ZB, vp.zoom));
	const int gap = std::max(1, UnScaleByZoom(RTS_ZB, vp.zoom));
	const int above = 17 * RTS_ZB;
	for (SquadID id : _rts_selection) {
		const Squad *sq = Squad::GetIfValid(id);
		if (!RtsIsOwnSquad(sq) || sq->IsVehicle() || sq->IsInBunker()) continue;
		int32_t tx;
		int32_t ty;
		sq->GetThreatPoint(tx, ty);
		for (SoldierID sid : sq->soldiers) {
			const Soldier *s = Soldier::Get(sid);
			if (!s->IsAlive()) continue;
			const uint level = to_underlying(RtsGetCover(s->x, s->y, tx, ty).cover);
			if (level == 0) continue;

			const Point &pt = s->screen;
			if (pt.x < vp.virtual_left - 8 * RTS_ZB || pt.x > vp.virtual_left + vp.virtual_width + 8 * RTS_ZB ||
					pt.y < vp.virtual_top || pt.y - above > vp.virtual_top + vp.virtual_height) continue;

			const int width = static_cast<int>(level) * (pip + gap) - gap;
			int left = UnScaleByZoom(pt.x - vp.virtual_left, vp.zoom) + vp.left - width / 2;
			const int top = UnScaleByZoom(pt.y - above - vp.virtual_top, vp.zoom) + vp.top;
			GfxFillRect(left - 1, top - 1, left + width, top + pip, PC_BLACK);
			for (uint i = 0; i < level; i++) {
				GfxFillRect(left, top, left + pip - 1, top + pip - 1, PC_WHITE);
				left += pip + gap;
			}
		}
	}
}

/**
 * Draw things on top of a viewport, in screen coordinates: flying bullets, health bars, the drag box.
 * Called from ViewportDoDraw() with _cur_dpi set up for screen coordinates.
 * @param vp The viewport being drawn.
 */
void RtsViewportDrawOverlay(const Viewport &vp)
{
	RtsEffectsDrawOverlay(vp);
	RtsDrawTownFlags(vp);
	RtsDrawPlaceBars(vp);
	RtsDrawWayBars(vp);
	if (Soldier::GetNumItems() != 0) {
		RtsDrawHealthBars(vp);
		RtsDrawPassengers(vp);
		RtsDrawCoverMarks(vp);
	}
	RtsDrawArtillery(vp);
	RtsDrawRidePaths(vp);
	RtsDrawIcons(vp);

	if (!_rts_box.active) return;
	Window *w = RtsGetMainWindow();
	if (w == nullptr || w->viewport == nullptr || &vp != static_cast<const Viewport *>(w->viewport.get())) return;

	Rect rect = RtsGetBoxRect();
	GfxDrawLine(rect.left, rect.top, rect.right, rect.top, PC_WHITE);
	GfxDrawLine(rect.left, rect.bottom, rect.right, rect.bottom, PC_WHITE);
	GfxDrawLine(rect.left, rect.top, rect.left, rect.bottom, PC_WHITE);
	GfxDrawLine(rect.right, rect.top, rect.right, rect.bottom, PC_WHITE);
}

/* ---------------------------------------------------------------------------------------------- */
/* Mouse controls                                                                                   */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Is the mouse free for RTS controls, i.e. no build tool or other placement is active?
 * @return \c true if the RTS controls may react.
 */
static bool RtsControlsAvailable()
{
	return _game_mode == GameMode::Normal && (_thd.place_mode & HT_DRAG_MASK) == HT_NONE && !(_thd.place_mode & HT_VEHICLE);
}

/**
 * Convert a screen position to viewport coordinates.
 * @param vp The viewport.
 * @param x Screen X.
 * @param y Screen Y.
 * @return Position in viewport coordinates.
 */
static Point RtsScreenToViewport(const Viewport &vp, int x, int y)
{
	return { ScaleByZoom(x - vp.left, vp.zoom) + vp.virtual_left, ScaleByZoom(y - vp.top, vp.zoom) + vp.virtual_top };
}

/**
 * Find a soldier under a screen position, or the first soldier of the squad whose icon is there.
 * @param vp The viewport.
 * @param x Screen X.
 * @param y Screen Y.
 * @param enemy Find an enemy of the local company instead of an own soldier.
 * @return The soldier closest to the position, or \c nullptr.
 */
static const Soldier *RtsFindSoldierAt(const Viewport &vp, int x, int y, bool enemy)
{
	/* The icons are drawn on top of everything. */
	if (const Squad *sq = Squad::GetIfValid(RtsFindIconAt(vp, x, y, enemy)); sq != nullptr) {
		for (SoldierID id : sq->soldiers) {
			const Soldier *s = Soldier::Get(id);
			if (s->IsOnMap() || (s->IsAlive() && s->seated)) return s;
		}
	}

	Point p = RtsScreenToViewport(vp, x, y);
	/* Soldiers are tiny: be generous with the click area, more so when zoomed out. */
	int margin = ScaleByZoom(3, vp.zoom);

	const Soldier *best = nullptr;
	int best_dist = INT_MAX;
	for (const Soldier *s : Soldier::Iterate()) {
		const Squad *sq = Squad::GetIfValid(s->squad);
		if (sq == nullptr || !s->IsOnMap()) continue;
		if (enemy ? !RtsAreEnemies(_local_company, sq->owner) : !RtsIsOwnSquad(sq)) continue;

		const Point &pt = s->screen;
		const bool vehicle = s->IsVehicle();
		int left = pt.x - (vehicle ? 11 : 3) * RTS_ZB - margin;
		int right = pt.x + (vehicle ? 11 : 4) * RTS_ZB + margin;
		int top = pt.y - (vehicle ? 14 : 12) * RTS_ZB - margin;
		int bottom = pt.y + (vehicle ? 6 : 1) * RTS_ZB + margin;
		if (p.x < left || p.x > right || p.y < top || p.y > bottom) continue;

		int dist = std::abs(p.x - pt.x) + std::abs(p.y - (pt.y - 6 * RTS_ZB));
		if (dist < best_dist) {
			best = s;
			best_dist = dist;
		}
	}
	return best;
}

/**
 * Find a civilian under a screen position.
 * @param vp The viewport.
 * @param x Screen X.
 * @param y Screen Y.
 * @return The civilian closest to the position, or \c nullptr.
 */
static const Civilian *RtsFindCivilianAt(const Viewport &vp, int x, int y)
{
	Point p = RtsScreenToViewport(vp, x, y);
	int margin = ScaleByZoom(3, vp.zoom);

	const Civilian *best = nullptr;
	int best_dist = INT_MAX;
	for (const Civilian *c : Civilian::Iterate()) {
		if (!c->IsVisible()) continue;
		const Point &pt = c->screen;
		int left = pt.x - 3 * RTS_ZB - margin;
		int right = pt.x + 4 * RTS_ZB + margin;
		int top = pt.y - 12 * RTS_ZB - margin;
		int bottom = pt.y + 1 * RTS_ZB + margin;
		if (p.x < left || p.x > right || p.y < top || p.y > bottom) continue;

		int dist = std::abs(p.x - pt.x) + std::abs(p.y - (pt.y - 6 * RTS_ZB));
		if (dist < best_dist) {
			best = c;
			best_dist = dist;
		}
	}
	return best;
}

/**
 * Find a house under a screen position. A click on the walls of a house lands on the ground
 * behind it, so the tiles in front of the clicked ground tile are tried too.
 * @param vp The viewport.
 * @param x Screen X.
 * @param y Screen Y.
 * @return A tile of the house, or INVALID_TILE.
 */
static TileIndex RtsFindHouseAt(const Viewport &vp, int x, int y)
{
	Point pt = TranslateXYToTileCoord(vp, x, y);
	if (pt.x < 0 || pt.y < 0) return INVALID_TILE;
	TileIndex ground = TileVirtXY(pt.x, pt.y);
	static const std::array<std::pair<int, int>, 5> in_front = {{ {0, 0}, {1, 1}, {1, 0}, {0, 1}, {2, 2} }};
	for (auto [dx, dy] : in_front) {
		uint tx = TileX(ground) + dx;
		uint ty = TileY(ground) + dy;
		if (tx > Map::MaxX() || ty > Map::MaxY()) continue;
		TileIndex tile = TileXY(tx, ty);
		if (IsTileType(tile, TileType::House)) return tile;
	}
	return INVALID_TILE;
}

/**
 * Find a road, track or bridge under a screen position. The span of a bridge is above the ground, so it is looked for
 * at every height above the ground where the click lands.
 * @param vp The viewport.
 * @param x Screen X.
 * @param y Screen Y.
 * @return The way, see RtsGetWayTile(), or INVALID_TILE.
 */
TileIndex RtsFindWayAt(const Viewport &vp, int x, int y)
{
	const Point ground = TranslateXYToTileCoord(vp, x, y);
	if (ground.x < 0 || ground.y < 0) return INVALID_TILE;

	const Point pt = RtsScreenToViewport(vp, x, y);
	const int ground_z = GetSlopePixelZ(ground.x, ground.y);
	for (int z = (_settings_game.construction.map_height_limit + 1) * static_cast<int>(TILE_HEIGHT); z > ground_z; z -= TILE_HEIGHT) {
		const Point at = InverseRemapCoords(pt.x, pt.y + z * RTS_ZB);
		if (at.x < 0 || at.y < 0 || at.x >= static_cast<int>(Map::MaxX() * TILE_SIZE) || at.y >= static_cast<int>(Map::MaxY() * TILE_SIZE)) continue;
		const TileIndex tile = TileVirtXY(at.x, at.y);
		if (!IsBridgeAbove(tile)) continue;
		const TileIndex end = GetSouthernBridgeEnd(tile);
		if (GetBridgePixelHeight(end) != z) continue;
		return RtsGetWayTile(end);
	}
	return RtsGetWayTile(TileVirtXY(ground.x, ground.y));
}

/**
 * Find a military building under a screen position.
 * @param vp The viewport.
 * @param x Screen X.
 * @param y Screen Y.
 * @return The building, or \c nullptr.
 */
static const RtsBuilding *RtsFindBuildingAt(const Viewport &vp, int x, int y)
{
	if (RtsBuilding::GetNumItems() == 0) return nullptr;
	/* The ground below the wall or roof that was clicked is further down on the screen. Buildings in front come first. */
	constexpr int MAX_HEIGHT = 24;
	constexpr int STEP = 2;
	for (int height = MAX_HEIGHT; height >= 0; height -= STEP) {
		const Point pt = TranslateXYToTileCoord(vp, x, y + UnScaleByZoom(height * RTS_ZB, vp.zoom), false);
		if (pt.x < 0 || pt.y < 0) continue;
		const RtsBuilding *b = RtsGetBuildingAt(TileVirtXY(pt.x, pt.y));
		if (b != nullptr && b->GetInfo().height >= height) return b;
	}
	return nullptr;
}

/**
 * Find the flag of a town under a screen position.
 * @param vp The viewport.
 * @param x Screen X.
 * @param y Screen Y.
 * @return The town, or TownID::Invalid().
 */
static TownID RtsFindTownFlagAt(const Viewport &vp, int x, int y)
{
	const Point p = RtsScreenToViewport(vp, x, y);
	const int margin = ScaleByZoom(4, vp.zoom);
	for (const auto &[town, t] : _rts_towns) {
		if (!Town::IsValidID(town)) continue;
		const Point pt = RtsGetFlagPoint(town);
		if (p.x >= pt.x - 2 * RTS_ZB - margin && p.x <= pt.x + 18 * RTS_ZB + margin && p.y >= pt.y - 32 * RTS_ZB - margin && p.y <= pt.y + RTS_ZB + margin) return town;
	}
	return TownID::Invalid();
}

/**
 * Left click in a viewport. Selects the squad of a clicked soldier, or opens the window of a military building or a town.
 * @param vp The viewport.
 * @param x Screen X.
 * @param y Screen Y.
 * @return \c true if the click was used.
 */
bool RtsHandleViewportClick(const Viewport &vp, int x, int y)
{
	if (!RtsControlsAvailable()) return false;

	/* The flags are drawn on top of everything but the icons. */
	if (RtsFindIconAt(vp, x, y, false) == SquadID::Invalid()) {
		if (const TownID town = RtsFindTownFlagAt(vp, x, y); town != TownID::Invalid()) {
			ShowRtsTownWindow(town);
			return true;
		}
	}

	const Soldier *s = RtsFindSoldierAt(vp, x, y, false);
	/* A click on a pillbox selects the squad inside, a second one opens the window of the pillbox. */
	const RtsBuilding *b = s == nullptr || s->in_bunker ? RtsFindBuildingAt(vp, x, y) : nullptr;
	const Squad *sq = s == nullptr ? nullptr : Squad::Get(s->squad);
	if (b != nullptr && b->type == RtsBuildingType::Pillbox) {
		const Squad *garrison = RtsGetGarrison(b);
		if (RtsIsOwnSquad(garrison)) sq = garrison;
	}
	if (sq == nullptr || (b != nullptr && !_shift_pressed && RtsIsSquadSelected(sq->index))) {
		if (b == nullptr) return false;
		ShowRtsBuildingWindow(b->index);
		return true;
	}

	if (_shift_pressed) {
		if (RtsIsSquadSelected(sq->index)) {
			RtsUnselect(sq);
		} else {
			RtsSelect(sq);
		}
	} else {
		RtsClearSelection();
		RtsSelect(sq);
	}
	return true;
}

/**
 * Left click in a viewport that nothing else wanted (empty land, houses, roads...).
 * Starts a possible drag box; a plain click clears the selection when the button is released.
 * @param vp The viewport.
 * @param x Screen X.
 * @param y Screen Y.
 */
void RtsViewportClickNotHandled(const Viewport &vp, int x, int y)
{
	if (!RtsControlsAvailable()) return;
	if (_settings_client.gui.scroll_mode == ViewportScrollMode::MapLMB) return; // Left drag scrolls the map.

	Window *w = RtsGetMainWindow();
	if (w == nullptr || w->viewport == nullptr || &vp != static_cast<const Viewport *>(w->viewport.get())) return;

	_rts_box.pending = true;
	_rts_box.active = false;
	_rts_box.start = { x, y };
	_rts_box.end = { x, y };
}

/** Select all own squads that have a soldier or their icon inside the drag box. */
static void RtsSelectInBox()
{
	Window *w = RtsGetMainWindow();
	if (w == nullptr || w->viewport == nullptr) return;
	const Viewport &vp = *w->viewport;

	Rect rect = RtsGetBoxRect();
	Point tl = RtsScreenToViewport(vp, rect.left, rect.top);
	Point br = RtsScreenToViewport(vp, rect.right, rect.bottom);

	if (!_shift_pressed) RtsClearSelection();
	for (const Soldier *s : Soldier::Iterate()) {
		const Squad *sq = Squad::GetIfValid(s->squad);
		if (!RtsIsOwnSquad(sq) || s->aboard) continue;

		/* Test the middle of the soldier's body. */
		Point pt = s->screen;
		pt.y -= 5 * RTS_ZB;
		if (pt.x >= tl.x && pt.x <= br.x && pt.y >= tl.y && pt.y <= br.y) RtsSelect(sq);
	}
	for (SquadID id : RtsFindIconsInBox(vp, rect)) {
		const Squad *sq = Squad::GetIfValid(id);
		if (RtsIsOwnSquad(sq)) RtsSelect(sq);
	}
}

/**
 * Right click on an own carrier: a selected squad gets in. More squads get into the other selected carriers.
 * Without a selected squad, the clicked carrier lets its squad out if it is selected itself.
 * @param carrier The clicked carrier.
 * @param squads The selected squads.
 * @return \c true if the click was an order for the carrier.
 */
static bool RtsOrderCarrier(const Squad *carrier, const std::vector<SquadID> &squads)
{
	std::vector<const Squad *> infantry;
	std::vector<const Squad *> carriers = { carrier };
	for (SquadID id : squads) {
		const Squad *sq = Squad::Get(id);
		if (!sq->IsVehicle()) {
			infantry.push_back(sq);
		} else if (sq != carrier && RtsIsCarrierFree(sq, nullptr)) {
			carriers.push_back(sq);
		}
	}
	/* A train can take several squads. */
	for (uint place = 1; place < RtsGetCarrierPlaces(carrier); place++) carriers.insert(carriers.begin(), carrier);

	if (infantry.empty()) {
		if (squads.size() != 1 || squads.front() != carrier->index || RtsGetPassengers(carrier) == nullptr) return false;
		Command<Commands::RtsUnload>::Post(STR_ERROR_RTS_CAN_T_UNLOAD, carrier->index);
		return true;
	}
	for (size_t i = 0; i < infantry.size() && i < carriers.size(); i++) {
		Command<Commands::RtsBoard>::Post(STR_ERROR_RTS_CAN_T_BOARD, infantry[i]->index, carriers[i]->index);
	}
	return true;
}

/**
 * Right click on a military building: shoot at it, build or repair it, or get in.
 * @param b The building.
 * @param[in,out] squads The selected squads; those that got an order here are removed.
 */
static void RtsOrderAtBuilding(const RtsBuilding *b, std::vector<SquadID> &squads)
{
	const Owner owner = b->GetOwner();
	if (RtsAreEnemies(_local_company, owner)) RtsExplainArtilleryOrder(b->GetCentre().x, b->GetCentre().y, nullptr, squads);
	bool inside = b->type != RtsBuildingType::Pillbox || !b->IsFinished() || RtsGetGarrison(b) != nullptr;
	std::erase_if(squads, [&](SquadID id) {
		const Squad *sq = Squad::Get(id);
		if (RtsAreEnemies(_local_company, owner)) {
			Command<Commands::RtsFireAt>::Post(STR_ERROR_RTS_CAN_T_SHOOT, id, CivilianID::Invalid(), b->tile);
			return true;
		}
		if (sq->bunker == b->index) return true; // It is there already.
		if (sq->IsEngineers() && b->NeedsWork()) {
			Command<Commands::RtsWork>::Post(STR_ERROR_RTS_CAN_T_WORK, id, b->index);
			return true;
		}
		if (!sq->IsVehicle() && !inside) {
			inside = true;
			Command<Commands::RtsEnter>::Post(STR_ERROR_RTS_CAN_T_BOARD, id, b->index);
			return true;
		}
		return false;
	});
}

/**
 * Send the selected squads to the clicked place. Several squads get neighbouring tiles.
 * @param vp The viewport.
 * @param x Screen X.
 * @param y Screen Y.
 */
static void RtsOrderSelectedSquads(const Viewport &vp, int x, int y)
{
	std::vector<SquadID> squads;
	for (SquadID id : _rts_selection) {
		if (RtsIsOwnSquad(Squad::GetIfValid(id))) squads.push_back(id);
	}
	if (squads.empty()) return;

	/* Clicked on an own carrier: get in or out. */
	const Soldier *own = RtsFindSoldierAt(vp, x, y, false);
	if (own != nullptr && RtsGetCarrierPlaces(Squad::Get(own->squad)) > 0 && RtsOrderCarrier(Squad::Get(own->squad), squads)) return;

	/* Clicked on an enemy: attack his squad. */
	const Soldier *enemy = RtsFindSoldierAt(vp, x, y, true);
	if (enemy != nullptr) {
		for (SquadID id : squads) {
			Command<Commands::RtsAttackSquad>::Post(STR_ERROR_RTS_CAN_T_ATTACK, id, enemy->squad);
		}
		const Squad *target = Squad::Get(enemy->squad);
		RtsExplainArtilleryOrder(target->x, target->y, target, squads);
		return;
	}

	const RtsBuilding *building = RtsFindBuildingAt(vp, x, y);
	if (building != nullptr) {
		RtsOrderAtBuilding(building, squads);
		if (squads.empty()) return;
	}

	const TileIndex way = RtsFindWayAt(vp, x, y);
	const bool broken = way != INVALID_TILE && RtsIsWayBroken(way);
	if (way != INVALID_TILE && (_shift_pressed ? !broken : (broken && !_ctrl_pressed))) {
		/* Shift: engineers blow up a road, track or bridge. Without: they repair a broken one. */
		std::erase_if(squads, [&](SquadID id) {
			if (!Squad::Get(id)->IsEngineers()) return false;
			if (_shift_pressed) {
				Command<Commands::RtsDemolish>::Post(STR_ERROR_RTS_CAN_T_BLOW_UP, id, way);
			} else {
				Command<Commands::RtsRepairWay>::Post(STR_ERROR_RTS_CAN_T_REPAIR, id, way);
			}
			return true;
		});
		if (squads.empty()) return;
	}

	/* Shift: shoot at a civilian, a house, or a road, track or bridge on purpose. */
	if (_shift_pressed) {
		const Civilian *civ = RtsFindCivilianAt(vp, x, y);
		TileIndex house = civ == nullptr ? RtsFindHouseAt(vp, x, y) : INVALID_TILE;
		if (civ == nullptr && (house == INVALID_TILE || (way != INVALID_TILE && RtsIsBridgeWay(way))) && way != INVALID_TILE) {
			/* Squads without explosives do nothing. When nobody has any, the player is told why. */
			auto has_explosives = [](SquadID id) { return RtsGetWeaponInfo(Squad::Get(id)->weapon).IsExplosive(); };
			if (std::ranges::any_of(squads, has_explosives)) std::erase_if(squads, [&](SquadID id) { return !has_explosives(id); });
			house = way;
		}
		if (civ != nullptr || house != INVALID_TILE) {
			for (SquadID id : squads) {
				Command<Commands::RtsFireAt>::Post(STR_ERROR_RTS_CAN_T_SHOOT, id, civ == nullptr ? CivilianID::Invalid() : civ->index, house);
			}
			if (civ == nullptr) RtsExplainArtilleryOrder(TileX(house) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2, TileY(house) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2, nullptr, squads);
			return;
		}
	}

	Point pt = TranslateXYToTileCoord(vp, x, y);
	if (pt.x < 0 || pt.y < 0) return;
	TileIndex target = TileVirtXY(pt.x, pt.y);

	/* Hand out tiles in growing squares around the target, skipping obstacles. */
	std::vector<TileIndex> dests;
	int tx = TileX(target);
	int ty = TileY(target);
	for (int ring = 0; dests.size() < squads.size() && ring < 16; ring++) {
		for (int dy = -ring; dy <= ring && dests.size() < squads.size(); dy++) {
			for (int dx = -ring; dx <= ring && dests.size() < squads.size(); dx++) {
				if (std::max(std::abs(dx), std::abs(dy)) != ring) continue;
				int nx = tx + dx;
				int ny = ty + dy;
				if (nx < 0 || ny < 0 || nx > static_cast<int>(Map::MaxX()) || ny > static_cast<int>(Map::MaxY())) continue;
				TileIndex t = TileXY(nx, ny);
				/* The first squad goes exactly where clicked; the path finder handles obstacles there. */
				if (dests.empty() || RtsIsTileWalkable(t)) dests.push_back(t);
			}
		}
	}

	for (size_t i = 0; i < squads.size(); i++) {
		/* A train goes to the tracks next to the click, the others may stand on free tiles around it. */
		TileIndex dest = i < dests.size() && Squad::Get(squads[i])->type != RtsUnitType::Train ? dests[i] : target;
		Command<Commands::RtsMoveSquad>::Post(STR_ERROR_RTS_CAN_T_MOVE_SQUAD, squads[i], dest, _ctrl_pressed);
	}
}

/**
 * A key was pressed and no window wanted it. Orders for the selected squads:
 * D digs a trench where the squad stands, U lets the squad out of a carrier or pillbox, or out of a train or road vehicle at the next stop.
 * @param keycode The key code, with modifiers.
 * @return EventState::Handled if the key was used.
 */
EventState RtsHandleKeypress(uint16_t keycode)
{
	if ((keycode != 'D' && keycode != 'U') || !RtsControlsAvailable()) return EventState::NotHandled;

	bool any = false;
	for (SquadID id : _rts_selection) {
		const Squad *sq = Squad::GetIfValid(id);
		if (!RtsIsOwnSquad(sq)) continue;
		if (keycode == 'U') {
			if (!sq->IsInBunker() && !sq->IsRiding() && RtsGetPassengers(sq) == nullptr) continue;
			Command<Commands::RtsUnload>::Post(STR_ERROR_RTS_CAN_T_UNLOAD, id);
			any = true;
			continue;
		}
		if (sq->IsVehicle()) continue;
		Command<Commands::RtsDigTrench>::Post(STR_ERROR_RTS_CAN_T_DIG, id);
		any = true;
	}
	return any ? EventState::Handled : EventState::NotHandled;
}

/**
 * Right button pressed in a viewport. It becomes a move order if it is released without dragging.
 * @param w The window of the viewport.
 * @param vp The viewport.
 * @param x Screen X.
 * @param y Screen Y.
 */
void RtsOnViewportRightClick(const Window *w, const Viewport &vp, int x, int y)
{
	_rts_right.pending = false;
	if (!RtsControlsAvailable() || _rts_selection.empty()) return;
	if (w != RtsGetMainWindow() || w->viewport == nullptr || &vp != static_cast<const Viewport *>(w->viewport.get())) return;

	_rts_right.pending = true;
	_rts_right.start = { x, y };
	_rts_right.moved = { 0, 0 };
}

/**
 * Called at the start of every mouse loop: follows drags of the RTS controls.
 * @return EventState::Handled while the RTS controls use the mouse.
 */
EventState RtsHandleMouseLoop()
{
	RtsUpdateBuildMenu(_rts_selection);

	if (_rts_right.pending && _right_button_down) {
		/* Right button held: hold the mouse movement back from the map scrolling until it is clearly a drag. */
		_rts_right.moved.x += _cursor.delta.x;
		_rts_right.moved.y += _cursor.delta.y;
		if (std::abs(_rts_right.moved.x) > RTS_RIGHT_DRAG_THRESHOLD || std::abs(_rts_right.moved.y) > RTS_RIGHT_DRAG_THRESHOLD) {
			/* A drag after all: give all the movement to the map scrolling, so no movement is lost. */
			_rts_right.pending = false;
			_cursor.delta = _rts_right.moved;
		} else {
			_cursor.delta = { 0, 0 };
		}
	} else if (_rts_right.pending) {
		/* Right button released without dragging: it is a move order. */
		_rts_right.pending = false;
		Window *w = RtsGetMainWindow();
		if (w != nullptr && w->viewport != nullptr && RtsControlsAvailable()) {
			RtsOrderSelectedSquads(*w->viewport, _rts_right.start.x, _rts_right.start.y);
		}
	}

	if (!_rts_box.pending) return EventState::NotHandled;

	if (_left_button_down) {
		if (!_rts_box.active &&
				(std::abs(_cursor.pos.x - _rts_box.start.x) > RTS_DRAG_THRESHOLD ||
				std::abs(_cursor.pos.y - _rts_box.start.y) > RTS_DRAG_THRESHOLD)) {
			_rts_box.active = true;
		}
		if (const Window *w = RtsGetMainWindow(); _rts_box.active && w != nullptr && w->viewport != nullptr) {
			/* Scrolling moves the old lines of the box with the map. */
			const Point scroll{ w->viewport->virtual_left, w->viewport->virtual_top };
			if (scroll != _rts_box.scroll) w->SetDirty();
			_rts_box.scroll = scroll;
		}
		if (_rts_box.active && (_cursor.pos.x != _rts_box.end.x || _cursor.pos.y != _rts_box.end.y)) {
			RtsMarkBoxDirty();
			_rts_box.end = _cursor.pos;
			RtsMarkBoxDirty();
		}
		return EventState::Handled;
	}

	/* Left button released. */
	if (_rts_box.active) {
		if (const Window *w = RtsGetMainWindow(); w != nullptr) w->SetDirty();
		RtsSelectInBox();
	} else if (!_shift_pressed) {
		RtsClearSelection();
	}
	_rts_box.pending = false;
	_rts_box.active = false;
	return EventState::Handled;
}

/**
 * Tile in the middle of the main viewport, e.g. to spawn units from the console.
 * @return The tile, or INVALID_TILE when there is no main viewport.
 */
TileIndex RtsGetMainViewportCentreTile()
{
	Window *w = RtsGetMainWindow();
	if (w == nullptr || w->viewport == nullptr) return INVALID_TILE;
	const Viewport &vp = *w->viewport;
	Point pt = TranslateXYToTileCoord(vp, vp.left + vp.width / 2, vp.top + vp.height / 2);
	if (pt.x < 0 || pt.y < 0) return INVALID_TILE;
	return TileVirtXY(pt.x, pt.y);
}
