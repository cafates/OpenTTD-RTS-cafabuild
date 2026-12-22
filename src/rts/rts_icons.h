/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_icons.h Icons above the squads and vehicles, and their marks on the smallmap.
 *
 * Only drawing: nothing here is part of the game state.
 */

#ifndef RTS_ICONS_H
#define RTS_ICONS_H

#include "rts_type.h"
#include "../company_type.h"
#include "../gfx_type.h"
#include "../viewport_type.h"

/** Which icons are drawn on top of which. */
enum class RtsIconLayer : uint8_t {
	Others = 0, ///< Squads of others.
	Own = 1, ///< Squads of the local company.
	Selected = 2, ///< Selected squads.
	End, ///< End marker.
};

/** The icon of a squad, as it is on the screen now. */
struct RtsIcon {
	SquadID squad = SquadID::Invalid(); ///< The squad.
	Owner owner = INVALID_OWNER; ///< Owner of the squad.
	SpriteID sprite = 0; ///< The picture.
	RtsIconLayer layer = RtsIconLayer::Others; ///< Drawing order.
	SpriteID ride = 0; ///< Picture of the vehicle that the squad rides on or waits for, drawn beside the icon; 0 for none.
	uint8_t stack = 0; ///< Number of icons below this one, when several squads ride together.
	Point pos{}; ///< Where the tip of the icon points, in viewport coordinates.
	TileIndex tile = INVALID_TILE; ///< Where the squad is, for the smallmap.
	Point town_name{}; ///< Militia: middle of the upper edge of the name of its town, in viewport coordinates.
	uint16_t town_name_width = 0; ///< Militia: width of the name of its town on the screen; 0 for other squads.

	bool operator==(const RtsIcon &) const = default;
};

void RtsUpdateIcons();
std::vector<const RtsIcon *> RtsGetIconsInDrawOrder();
void RtsDrawIcons(const Viewport &vp);
void RtsDrawSmallMapMark(const RtsIcon &icon, int x, int y);
SquadID RtsFindIconAt(const Viewport &vp, int x, int y, bool enemy);
std::vector<SquadID> RtsFindIconsInBox(const Viewport &vp, const Rect &box);

#endif /* RTS_ICONS_H */
