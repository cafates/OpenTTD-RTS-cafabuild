/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */


/** @file rts_base_gui.h Windows of the towns and military buildings, and the build menu of the engineers. */

#ifndef RTS_BASE_GUI_H
#define RTS_BASE_GUI_H

#include "rts_type.h"
#include "../town_type.h"

void ShowRtsTownWindow(TownID town);
void ShowRtsBuildingWindow(RtsBuildingID building);
void RtsUpdateBuildMenu(std::span<const SquadID> selection);
void RtsClearBuildMenu();
std::vector<TileIndex> RtsGetShownRallyPoints();

#endif /* RTS_BASE_GUI_H */
