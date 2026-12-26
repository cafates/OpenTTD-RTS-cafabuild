/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_gui.h Drawing of the RTS units and their mouse controls.
 *
 * Everything here is local to one player (selection, drag box) and never changes
 * the game state directly: orders are sent as commands.
 */

#ifndef RTS_GUI_H
#define RTS_GUI_H

#include "rts_type.h"
#include "../gfx_type.h"
#include "../viewport_type.h"
#include "../window_type.h"

struct Window;
struct RtsShell;

/* Selection. */
void RtsDeselectSquad(SquadID squad_id);
bool RtsIsSquadSelected(SquadID squad_id);
void RtsOnSquadOrderChanged(const Squad *sq);

/* Hooks in viewport.cpp. */
void RtsViewportAddUnits(const DrawPixelInfo *dpi);
void RtsViewportDrawOverlay(const Viewport &vp);
bool RtsHandleViewportClick(const Viewport &vp, int x, int y);
void RtsViewportClickNotHandled(const Viewport &vp, int x, int y);

/* Hooks in window.cpp. */
EventState RtsHandleMouseLoop();
void RtsOnViewportRightClick(const Window *w, const Viewport &vp, int x, int y);
EventState RtsHandleKeypress(uint16_t keycode);

/* Artillery, see rts_artillery_gui.cpp. */
void RtsMarkShellDirty(const RtsShell &shell);
void RtsUpdateArtilleryRanges();
void RtsDrawArtillery(const Viewport &vp);
void RtsExplainArtilleryOrder(int32_t x, int32_t y, const Squad *target, const std::vector<SquadID> &squads);

void RtsDrawBar(const Viewport &vp, const Point &pt, int size, uint part, uint full, PixelColour colour);
void RtsMarkRallyDirty(TileIndex tile);
void RtsMarkWayBarDirty(int32_t x, int32_t y);
TileIndex RtsFindWayAt(const Viewport &vp, int x, int y);
TileIndex RtsGetMainViewportCentreTile();
Colours RtsGetOwnerColour(Owner owner);
PaletteID RtsGetOwnerPalette(Owner owner);

#endif /* RTS_GUI_H */
