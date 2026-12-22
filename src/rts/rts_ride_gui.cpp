/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_ride_gui.cpp The way of the selected squads that ride on a train or road vehicle, drawn on the map.
 *
 * White dots along the walk to the station, bigger yellow ones along the ride, white ones for the walk after it.
 * The ride and the last walk are straight lines: the squad does not know the tracks, and plans the walk when it is there.
 * Only for the picture, not part of the simulation.
 */

#include "../stdafx.h"
#include "../company_func.h"
#include "../gfx_func.h"
#include "../map_func.h"
#include "../station_base.h"
#include "../viewport_func.h"
#include "../viewport_type.h"
#include "../zoom_func.h"
#include "rts_gui.h"
#include "rts_ride.h"
#include "rts_unit.h"

#include "../safeguards.h"

/** Distance between two dots, in RTS units. */
static constexpr int RTS_DOT_SPACING = RTS_TILE_UNITS / 2;

/** A dot of the way. */
struct RtsRideDot {
	int32_t x; ///< X in viewport coordinates.
	int32_t y; ///< Y in viewport coordinates.
	uint32_t number; ///< Counted from the end of the line, to leave some out when zoomed out.
	bool ride; ///< Is it part of the ride, not of a walk?

	auto operator<=>(const RtsRideDot &) const = default;
};

/** The dots as they are on the screen, in order. */
static std::vector<RtsRideDot> _rts_ride_dots;

/**
 * Half the size of a dot on the screen.
 * @param ride Is it part of the ride?
 * @return Number of pixels, without the black edge.
 */
static int RtsGetDotSize(bool ride)
{
	return ScaleGUITrad(ride ? 2 : 1);
}

/**
 * Add the dots of a line. They are counted from its end, so they stay in place while the start moves.
 * @param dots The list.
 * @param line The corners of the line in RTS units.
 * @param ride Is it part of the ride?
 */
static void RtsAddDots(std::vector<RtsRideDot> &dots, const std::vector<Point> &line, bool ride)
{
	uint32_t number = 0;
	int64_t next = RTS_DOT_SPACING; // Distance from the current corner to the next dot.
	for (size_t i = line.size() - 1; i > 0; i--) {
		const Point &a = line[i];
		const Point &b = line[i - 1];
		const int64_t len = static_cast<int64_t>(RtsIntSqrt(static_cast<uint64_t>(RtsDistanceSquared(a.x, a.y, b.x, b.y))));
		for (; next < len; next += RTS_DOT_SPACING) {
			const int32_t x = a.x + static_cast<int32_t>((b.x - a.x) * next / len);
			const int32_t y = a.y + static_cast<int32_t>((b.y - a.y) * next / len);
			const Point pt = RtsToScreen(x, y, RtsGroundHeight(x, y));
			dots.push_back({ pt.x, pt.y, number++, ride });
		}
		next -= len;
	}
}

/**
 * Middle of a tile.
 * @param tile The tile.
 * @return The point in RTS units.
 */
static Point RtsTileCentre(TileIndex tile)
{
	return { static_cast<int>(TileX(tile)) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2, static_cast<int>(TileY(tile)) * RTS_TILE_UNITS + RTS_TILE_UNITS / 2 };
}

/**
 * Redraw the place of a dot in all viewports.
 * @param dot The dot.
 */
static void RtsMarkDotDirty(const RtsRideDot &dot)
{
	/* Large enough for the furthest zoom level. */
	const int size = (RtsGetDotSize(dot.ride) + 2) << to_underlying(ZoomLevel::Max);
	MarkAllViewportsDirty(dot.x - size, dot.y - size, dot.x + size, dot.y + size);
}

/** Bring the dots up to date with the squads. Called before every drawing of the screen. */
void RtsUpdateRidePaths()
{
	std::vector<RtsRideDot> dots;
	for (const Squad *sq : Squad::Iterate()) {
		if (sq->ride_state == RtsRideState::None || sq->owner != _local_company || !RtsIsSquadSelected(sq->index)) continue;
		const Station *from = Station::GetIfValid(sq->ride_from);
		const Station *to = Station::GetIfValid(sq->ride_to);
		if (from == nullptr || to == nullptr) continue;

		if (sq->ride_state == RtsRideState::ToStop && !sq->path.empty()) {
			std::vector<Point> line = { { sq->x, sq->y } };
			for (size_t i = sq->path_pos; i < sq->path.size(); i++) line.push_back(RtsTileCentre(sq->path[i]));
			RtsAddDots(dots, line, false);
		}
		RtsAddDots(dots, { RtsTileCentre(from->xy), RtsTileCentre(to->xy) }, true);
		const TileIndex goal = sq->GetOrderTile();
		if (goal != INVALID_TILE && !sq->ride_leave) RtsAddDots(dots, { RtsTileCentre(to->xy), RtsTileCentre(goal) }, false);
	}
	std::ranges::sort(dots);

	std::vector<RtsRideDot> changed;
	std::ranges::set_symmetric_difference(_rts_ride_dots, dots, std::back_inserter(changed));
	for (const RtsRideDot &dot : changed) RtsMarkDotDirty(dot);
	_rts_ride_dots = std::move(dots);
}

/**
 * Draw the dots on top of a viewport.
 * @param vp The viewport being drawn.
 */
void RtsDrawRidePaths(const Viewport &vp)
{
	/* The further away, the fewer dots: about 16 pixels from one to the next. */
	const uint32_t step = 1U << std::max(0, to_underlying(vp.zoom) - to_underlying(ZoomLevel::Normal));
	for (const RtsRideDot &dot : _rts_ride_dots) {
		if (dot.number % step != 0) continue;
		const int x = UnScaleByZoom(dot.x - vp.virtual_left, vp.zoom) + vp.left;
		const int y = UnScaleByZoom(dot.y - vp.virtual_top, vp.zoom) + vp.top;
		const int size = RtsGetDotSize(dot.ride);
		if (x + size + 1 < _cur_dpi->left || x - size - 1 >= _cur_dpi->left + _cur_dpi->width || y + size + 1 < _cur_dpi->top || y - size - 1 >= _cur_dpi->top + _cur_dpi->height) continue;
		GfxFillRect(x - size - 1, y - size - 1, x + size + 1, y + size + 1, PC_BLACK);
		GfxFillRect(x - size, y - size, x + size, y + size, dot.ride ? PC_YELLOW : PC_WHITE);
	}
}
