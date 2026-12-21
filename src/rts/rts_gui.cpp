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
 *  - left drag on the map: select all own squads in the box (Shift: add);
 *  - left click on empty land: clear the selection;
 *  - right click (without dragging): send the selected squads there.
 *    Dragging with the right button still scrolls the map as usual, but only once the
 *    mouse moved a few pixels: a shaky click does not move the map and still gives the order.
 */

#include "../stdafx.h"
#include "../command_func.h"
#include "../company_func.h"
#include "../gfx_func.h"
#include "../landscape.h"
#include "../map_func.h"
#include "../openttd.h"
#include "../palette_func.h"
#include "../tilehighlight_type.h"
#include "../viewport_func.h"
#include "../window_func.h"
#include "../window_gui.h"
#include "../zoom_func.h"
#include "rts_gui.h"
#include "rts_unit.h"
#include "rts_cmd.h"
#include "rts_pathfind.h"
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
 * Redraw the destination flag of a squad.
 * @param sq The squad.
 */
static void RtsMarkDestDirty(const Squad *sq)
{
	if (sq->dest == INVALID_TILE) return;
	int wx = TileX(sq->dest) * TILE_SIZE + TILE_SIZE / 2;
	int wy = TileY(sq->dest) * TILE_SIZE + TILE_SIZE / 2;
	Point pt = RemapCoords(wx, wy, GetSlopePixelZ(wx, wy));
	MarkAllViewportsDirty(pt.x - 4 * RTS_ZB, pt.y - 14 * RTS_ZB, pt.x + 10 * RTS_ZB, pt.y + 4 * RTS_ZB);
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
 * Add the RTS units to a part of a viewport that is being drawn.
 * @param dpi Area being drawn, in viewport coordinates.
 */
void RtsViewportAddUnits(const DrawPixelInfo *dpi)
{
	if (Soldier::GetNumItems() == 0) return;

	const int l = dpi->left;
	const int t = dpi->top;
	const int r = dpi->left + dpi->width;
	const int b = dpi->top + dpi->height;

	/* The box is one world pixel behind the soldier, so it sorts well against buildings. */
	static const SpriteBounds bounds{{-1, -1, 0}, {2, 2, 10}, {1, 1, 0}};

	for (const Soldier *s : Soldier::Iterate()) {
		if (s->coord.right < l || s->coord.left > r || s->coord.bottom < t || s->coord.top > b) continue;

		const Squad *sq = Squad::GetIfValid(s->squad);
		if (sq == nullptr) continue;

		uint frame = s->moving ? 1 + (s->anim / 4) % RTS_SOLDIER_WALK_FRAMES : 0;
		SpriteID image = SPR_RTS_SOLDIER + to_underlying(s->direction) * RTS_SOLDIER_FRAMES + frame;
		PaletteID pal = GetCompanyPalette(sq->owner);
		int wx = s->WorldX();
		int wy = s->WorldY();

		/* Sort at the whole world pixel, but draw at the exact position, so walking looks smooth. */
		Point base = RemapCoords(wx, wy, s->z);
		Point shift = { s->screen.x - base.x, s->screen.y - base.y };

		if (RtsIsOwnSquad(sq) && RtsIsSquadSelected(sq->index)) {
			StartSpriteCombine();
			AddSortableSpriteToDrawShifted(SPR_RTS_SELECTION_RING, PAL_NONE, wx, wy, s->z, bounds, shift);
			AddSortableSpriteToDrawShifted(image, pal, wx, wy, s->z, bounds, shift);
			EndSpriteCombine();
		} else {
			AddSortableSpriteToDrawShifted(image, pal, wx, wy, s->z, bounds, shift);
		}
	}

	/* Destination flags of the selected squads that are on their way. */
	static const SpriteBounds flag_bounds{{0, 0, 0}, {1, 1, 10}, {}};
	for (SquadID id : _rts_selection) {
		const Squad *sq = Squad::GetIfValid(id);
		if (!RtsIsOwnSquad(sq) || sq->dest == INVALID_TILE) continue;

		int wx = TileX(sq->dest) * TILE_SIZE + TILE_SIZE / 2;
		int wy = TileY(sq->dest) * TILE_SIZE + TILE_SIZE / 2;
		int wz = GetSlopePixelZ(wx, wy);
		Point pt = RemapCoords(wx, wy, wz);
		if (pt.x + 10 * RTS_ZB < l || pt.x - 4 * RTS_ZB > r || pt.y + 4 * RTS_ZB < t || pt.y - 14 * RTS_ZB > b) continue;
		AddSortableSpriteToDraw(SPR_RTS_DEST_FLAG, GetCompanyPalette(sq->owner), wx, wy, wz, flag_bounds);
	}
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
 * Draw things on top of a viewport, in screen coordinates (the drag box).
 * Called from ViewportDoDraw() with _cur_dpi set up for screen coordinates.
 * @param vp The viewport being drawn.
 */
void RtsViewportDrawOverlay(const Viewport &vp)
{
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
 * Find the own soldier under a screen position.
 * @param vp The viewport.
 * @param x Screen X.
 * @param y Screen Y.
 * @return The soldier closest to the position, or \c nullptr.
 */
static const Soldier *RtsFindOwnSoldierAt(const Viewport &vp, int x, int y)
{
	Point p = RtsScreenToViewport(vp, x, y);
	/* Soldiers are tiny: be generous with the click area, more so when zoomed out. */
	int margin = ScaleByZoom(3, vp.zoom);

	const Soldier *best = nullptr;
	int best_dist = INT_MAX;
	for (const Soldier *s : Soldier::Iterate()) {
		if (!RtsIsOwnSquad(Squad::GetIfValid(s->squad))) continue;

		const Point &pt = s->screen;
		int left = pt.x - 3 * RTS_ZB - margin;
		int right = pt.x + 4 * RTS_ZB + margin;
		int top = pt.y - 12 * RTS_ZB - margin;
		int bottom = pt.y + 1 * RTS_ZB + margin;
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
 * Left click in a viewport. Selects the squad of a clicked soldier.
 * @param vp The viewport.
 * @param x Screen X.
 * @param y Screen Y.
 * @return \c true if the click was used.
 */
bool RtsHandleViewportClick(const Viewport &vp, int x, int y)
{
	if (!RtsControlsAvailable()) return false;

	const Soldier *s = RtsFindOwnSoldierAt(vp, x, y);
	if (s == nullptr) return false;

	const Squad *sq = Squad::Get(s->squad);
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

/** Select all own squads that have a soldier inside the drag box. */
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
		if (!RtsIsOwnSquad(sq)) continue;

		/* Test the middle of the soldier's body. */
		Point pt = s->screen;
		pt.y -= 5 * RTS_ZB;
		if (pt.x >= tl.x && pt.x <= br.x && pt.y >= tl.y && pt.y <= br.y) RtsSelect(sq);
	}
}

/**
 * Send the selected squads to the clicked place. Several squads get neighbouring tiles.
 * @param vp The viewport.
 * @param x Screen X.
 * @param y Screen Y.
 */
static void RtsOrderSelectedSquads(const Viewport &vp, int x, int y)
{
	Point pt = TranslateXYToTileCoord(vp, x, y);
	if (pt.x < 0 || pt.y < 0) return;
	TileIndex target = TileVirtXY(pt.x, pt.y);

	std::vector<SquadID> squads;
	for (SquadID id : _rts_selection) {
		if (RtsIsOwnSquad(Squad::GetIfValid(id))) squads.push_back(id);
	}
	if (squads.empty()) return;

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
		TileIndex dest = i < dests.size() ? dests[i] : target;
		Command<Commands::RtsMoveSquad>::Post(STR_ERROR_RTS_CAN_T_MOVE_SQUAD, squads[i], dest);
	}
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
		if (_rts_box.active && (_cursor.pos.x != _rts_box.end.x || _cursor.pos.y != _rts_box.end.y)) {
			RtsMarkBoxDirty();
			_rts_box.end = _cursor.pos;
			RtsMarkBoxDirty();
		}
		return EventState::Handled;
	}

	/* Left button released. */
	if (_rts_box.active) {
		RtsMarkBoxDirty();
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
