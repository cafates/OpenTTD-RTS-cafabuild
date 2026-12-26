/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_artillery_gui.cpp Drawing of the artillery: shells in the air, the reach of the selected guns, and how far they are deployed.
 *
 * Nothing here is part of the game state.
 */

#include "../stdafx.h"
#include "../company_func.h"
#include "../error.h"
#include "../gfx_func.h"
#include "../map_func.h"
#include "../palette_func.h"
#include "../strings_func.h"
#include "../viewport_func.h"
#include "../window_func.h"
#include "../window_gui.h"
#include "../zoom_func.h"
#include "../network/network.h"
#include "rts_artillery.h"
#include "rts_combat.h"
#include "rts_gui.h"
#include "rts_unit.h"
#include "rts_vehicle.h"

#include "table/strings.h"

#include "../safeguards.h"

/** Size of a world pixel in viewport coordinates, as a signed number. */
static constexpr int RTS_ZB = static_cast<int>(ZOOM_BASE);
/** The shells fly this high: the distance divided by this. */
static constexpr int32_t RTS_SHELL_ARC = 4;
/** Dashes in the circle that shows the reach of a gun. */
static constexpr int RTS_RANGE_DASHES = 120;

/** The reach of a gun as it is shown on the map. */
struct RtsShownRange {
	int32_t x; ///< X of the gun in RTS units.
	int32_t y; ///< Y of the gun in RTS units.
	RtsWeapon weapon; ///< Its weapon.

	bool operator==(const RtsShownRange &) const = default;
};

/** The circles on the screen. */
static std::vector<RtsShownRange> _rts_shown_ranges;

/**
 * Convert a point to screen coordinates.
 * @param vp The viewport.
 * @param pt The point in viewport coordinates.
 * @return The point on the screen.
 */
static Point RtsViewportToScreen(const Viewport &vp, const Point &pt)
{
	return { UnScaleByZoom(pt.x - vp.virtual_left, vp.zoom) + vp.left, UnScaleByZoom(pt.y - vp.virtual_top, vp.zoom) + vp.top };
}

/**
 * Where a shell is now.
 * @param shell The shell.
 * @param ago Look this many ticks back, for its trail.
 * @return The point in viewport coordinates.
 */
static Point RtsShellPos(const RtsShell &shell, int ago)
{
	const int64_t flight = shell.flight;
	const int64_t done = std::max<int64_t>(0, flight - shell.left - ago);
	const int32_t x = shell.from_x + static_cast<int32_t>((shell.x - shell.from_x) * done / flight);
	const int32_t y = shell.from_y + static_cast<int32_t>((shell.y - shell.from_y) * done / flight);
	const int32_t z0 = RtsGroundHeight(shell.from_x, shell.from_y) + 8 * RTS_SUBPIXELS;
	const int32_t z1 = RtsGroundHeight(shell.x, shell.y);
	const int64_t dist = RtsIntSqrt(static_cast<uint64_t>(RtsDistanceSquared(shell.from_x, shell.from_y, shell.x, shell.y)));
	const int64_t arc = dist / RTS_SHELL_ARC * 4 * done * (flight - done) / (flight * flight);
	return RtsToScreen(x, y, z0 + static_cast<int32_t>((z1 - z0) * done / flight + arc));
}

/** Length of the trail of a shell, in ticks. */
static constexpr int RTS_SHELL_TRAIL = 2;

/**
 * Redraw the place where a shell is now.
 * @param shell The shell.
 */
void RtsMarkShellDirty(const RtsShell &shell)
{
	if (_network_dedicated) return;
	const Point a = RtsShellPos(shell, 0);
	const Point b = RtsShellPos(shell, RTS_SHELL_TRAIL);
	MarkAllViewportsDirty(std::min(a.x, b.x) - 2 * RTS_ZB, std::min(a.y, b.y) - 2 * RTS_ZB, std::max(a.x, b.x) + 2 * RTS_ZB, std::max(a.y, b.y) + 2 * RTS_ZB);
}

/**
 * Draw the shells in the air.
 * @param vp The viewport being drawn.
 */
static void RtsDrawShells(const Viewport &vp)
{
	if (vp.zoom > ZoomLevel::Out4x) return;
	const int size = std::max(1, UnScaleByZoom(2 * RTS_ZB, vp.zoom));
	for (const RtsShell &shell : _rts_shells) {
		const Point head = RtsViewportToScreen(vp, RtsShellPos(shell, 0));
		if (head.x < _cur_dpi->left - 64 || head.x > _cur_dpi->left + _cur_dpi->width + 64 || head.y < _cur_dpi->top - 64 || head.y > _cur_dpi->top + _cur_dpi->height + 64) continue;
		const Point tail = RtsViewportToScreen(vp, RtsShellPos(shell, RTS_SHELL_TRAIL));
		GfxDrawLine(tail.x, tail.y, head.x, head.y, PC_GREY, std::max(1, size / 2));
		GfxFillRect(head.x - size / 2, head.y - size / 2, head.x - size / 2 + size - 1, head.y - size / 2 + size - 1, PC_BLACK);
	}
}

/**
 * Draw how far the guns of the local company are deployed or packed up.
 * @param vp The viewport being drawn.
 */
static void RtsDrawDeployBars(const Viewport &vp)
{
	if (vp.zoom > ZoomLevel::Out4x) return;
	for (const Squad *sq : Squad::Iterate()) {
		if (sq->owner != _local_company || !sq->IsVehicle() || sq->soldiers.empty()) continue;
		const uint full = RtsGetVehicleInfo(sq->type).deploy_ticks;
		const Soldier *v = Soldier::Get(sq->soldiers.front());
		if (full == 0 || v->deploy == 0 || v->deploy >= full) continue;
		RtsDrawBar(vp, { v->screen.x, v->screen.y - 25 * RTS_ZB }, 18, v->deploy, full, PC_YELLOW);
	}
}

/**
 * Draw a dashed circle on the ground.
 * @param vp The viewport being drawn.
 * @param range Centre of the circle.
 * @param radius Its radius in RTS units.
 * @param colour Its colour.
 */
static void RtsDrawRangeCircle(const Viewport &vp, const RtsShownRange &range, int32_t radius, PixelColour colour)
{
	const int32_t max_x = Map::MaxX() * RTS_TILE_UNITS;
	const int32_t max_y = Map::MaxY() * RTS_TILE_UNITS;
	const int width = vp.zoom <= ZoomLevel::Normal ? 2 : 1;
	auto point = [&](double angle, Point &pt) {
		const int32_t x = range.x + static_cast<int32_t>(radius * std::cos(angle));
		const int32_t y = range.y + static_cast<int32_t>(radius * std::sin(angle));
		if (x < 0 || y < 0 || x >= max_x || y >= max_y) return false;
		pt = RtsViewportToScreen(vp, RtsToScreen(x, y, RtsGroundHeight(x, y)));
		return true;
	};
	constexpr double step = 2 * 3.14159265358979 / RTS_RANGE_DASHES;
	for (int i = 0; i < RTS_RANGE_DASHES; i++) {
		Point a, b;
		if (!point(i * step, a) || !point((i + 0.5) * step, b)) continue;
		if (std::max(a.x, b.x) < _cur_dpi->left || std::min(a.x, b.x) > _cur_dpi->left + _cur_dpi->width || std::max(a.y, b.y) < _cur_dpi->top || std::min(a.y, b.y) > _cur_dpi->top + _cur_dpi->height) continue;
		GfxDrawLine(a.x + 1, a.y + 1, b.x + 1, b.y + 1, PC_BLACK, width);
		GfxDrawLine(a.x, a.y, b.x, b.y, colour, width);
	}
}

/** Bring the circles that show the reach of the selected guns up to date. Called before every drawing of the screen. */
void RtsUpdateArtilleryRanges()
{
	std::vector<RtsShownRange> ranges;
	for (const Squad *sq : Squad::Iterate()) {
		/* Not while they drive: the whole screen would have to be redrawn all the time. */
		if (sq->owner != _local_company || sq->state != SquadState::Idle || !RtsIsSquadSelected(sq->index) || !RtsGetHeavyWeapon(sq).IsArtillery()) continue;
		ranges.push_back({ sq->x, sq->y, sq->type == RtsUnitType::Train ? RtsWeapon::TrainHowitzer : sq->weapon });
	}
	if (ranges == _rts_shown_ranges) return;
	_rts_shown_ranges = std::move(ranges);
	Window *w = GetMainWindow();
	if (w != nullptr) w->SetDirty();
}

/**
 * Draw everything of the artillery on top of a viewport.
 * @param vp The viewport being drawn.
 */
void RtsDrawArtillery(const Viewport &vp)
{
	const Window *w = GetMainWindow();
	if (w != nullptr && &vp == static_cast<const Viewport *>(w->viewport.get())) {
		for (const RtsShownRange &range : _rts_shown_ranges) {
			const RtsWeaponInfo &wi = RtsGetWeaponInfo(range.weapon);
			RtsDrawRangeCircle(vp, range, wi.range, PC_WHITE);
			RtsDrawRangeCircle(vp, range, wi.min_range, PC_RED);
		}
	}
	RtsDrawShells(vp);
	RtsDrawDeployBars(vp);
}

/**
 * The player ordered guns to shoot at something: tell him when they cannot shoot at it yet.
 * @param x X of the target in RTS units.
 * @param y Y of the target in RTS units.
 * @param target The enemy, or \c nullptr for a building, road, track or bridge.
 * @param squads The squads that got the order.
 */
void RtsExplainArtilleryOrder(int32_t x, int32_t y, const Squad *target, const std::vector<SquadID> &squads)
{
	bool any = false;
	bool all_too_close = true;
	for (SquadID id : squads) {
		const Squad *sq = Squad::GetIfValid(id);
		if (sq == nullptr || !RtsGetHeavyWeapon(sq).IsArtillery()) continue;
		any = true;
		const int64_t min_range = RtsGetHeavyWeapon(sq).min_range;
		if (RtsDistanceSquared(sq->x, sq->y, x, y) >= min_range * min_range) all_too_close = false;
	}
	if (!any) return;
	if (all_too_close) {
		ShowErrorMessage(GetEncodedString(STR_ERROR_RTS_ARTILLERY_TOO_CLOSE), {}, WarningLevel::Info);
	} else if (target != nullptr ? !RtsIsSquadSeen(_local_company, target) : !RtsIsPointSeen(_local_company, x, y)) {
		ShowErrorMessage(GetEncodedString(STR_ERROR_RTS_ARTILLERY_NOT_SEEN), {}, WarningLevel::Info);
	}
}
