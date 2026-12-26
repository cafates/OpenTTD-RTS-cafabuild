/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_icons.cpp Icons above the squads and vehicles, and their marks on the smallmap.
 *
 * The icons have the same size on the screen at every zoom level, so units can be found from far away.
 * The list of icons is refreshed once per frame and compared with the previous one, so only the parts of
 * the screen where an icon changed are drawn again. Drawing and clicks use this list too: what the player
 * sees is what he clicks on.
 */

#include "../stdafx.h"
#include "../company_base.h"
#include "../company_func.h"
#include "../gfx_func.h"
#include "../landscape.h"
#include "../map_func.h"
#include "../openttd.h"
#include "../palette_func.h"
#include "../progress.h"
#include "../town.h"
#include "../window_func.h"
#include "../window_gui.h"
#include "../zoom_func.h"
#include "rts_building.h"
#include "rts_gui.h"
#include "rts_icons.h"
#include "rts_ride.h"
#include "rts_sprites.h"
#include "rts_unit.h"

#include "../safeguards.h"

/** Size of a world pixel in viewport coordinates, as a signed number. */
static constexpr int RTS_ZB = static_cast<int>(ZOOM_BASE);

/** Height of the icon above the feet of a soldier, in world pixels: above the health bar and the cover marks. */
static constexpr int RTS_ICON_ABOVE_SOLDIER = 19;
/** Height of the icon above a vehicle, in world pixels: above the health bar and the marks of the passengers. */
static constexpr int RTS_ICON_ABOVE_VEHICLE = 31;
/** Height of the icon above the roof of a pillbox, in world pixels. */
static constexpr int RTS_ICON_ABOVE_ROOF = 14;
/** How far a soldier may stand behind the middle of the squad and still move the icon up, in world pixels. */
static constexpr int RTS_ICON_MAX_SPREAD = 10;

/** The icons as they are on the screen, ordered by squad. */
static std::vector<RtsIcon> _rts_icons;

/**
 * Where the icon of a squad belongs.
 * @param sq The squad.
 * @return The point in viewport coordinates, or std::nullopt if the squad has no icon now.
 */
static std::optional<Point> RtsGetIconPos(const Squad *sq)
{
	if (sq->IsAboard()) return std::nullopt; // The carrier has an icon.

	if (const RtsBuilding *b = RtsBuilding::GetIfValid(sq->bunker); b != nullptr) {
		const Point centre = b->GetCentre();
		const Point roof = RemapCoords(centre.x / RTS_SUBPIXELS, centre.y / RTS_SUBPIXELS, GetTileMaxPixelZ(b->tile) + b->GetInfo().height);
		return Point{ roof.x, roof.y - RTS_ICON_ABOVE_ROOF * RTS_ZB };
	}

	if (sq->IsRiding()) {
		const Point &seat = Soldier::Get(sq->soldiers.front())->screen;
		return Point{ seat.x, seat.y - RTS_ICON_ABOVE_SOLDIER * RTS_ZB };
	}

	if (sq->type == RtsUnitType::Train) {
		/* A long train on a slope or in a curve: the icon belongs to the locomotive. */
		const Soldier *engine = Soldier::Get(sq->soldiers.front());
		if (!engine->IsOnMap()) return std::nullopt; // In a tunnel or depot.
		return Point{ engine->screen.x, engine->screen.y - RTS_ICON_ABOVE_VEHICLE * RTS_ZB };
	}

	std::vector<int> xs;
	std::vector<int> ys;
	for (SoldierID id : sq->soldiers) {
		const Soldier *s = Soldier::GetIfValid(id);
		if (s == nullptr || !s->IsOnMap()) continue;
		xs.push_back(s->screen.x);
		ys.push_back(s->screen.y);
	}
	if (xs.empty()) return std::nullopt;

	/* The median, not the average: a soldier who lags behind does not pull the icon away from the others. */
	auto median = [](std::vector<int> &v) {
		std::ranges::sort(v);
		return (v[(v.size() - 1) / 2] + v[v.size() / 2]) / 2;
	};
	const int x = median(xs);
	const int middle = median(ys);

	/* Above the head of the soldier furthest back, unless he is far away from the others. */
	const int y = std::max(ys.front(), middle - RTS_ICON_MAX_SPREAD * RTS_ZB);
	return Point{ x, y - (sq->IsVehicle() ? RTS_ICON_ABOVE_VEHICLE : RTS_ICON_ABOVE_SOLDIER) * RTS_ZB };
}

/**
 * Where the tip of an icon is on the screen.
 * The militia stands in the middle of its town: its icon moves up when it would hide the name of the town.
 * @param vp The viewport.
 * @param icon The icon.
 * @return The point on the screen.
 */
static Point RtsGetIconTip(const Viewport &vp, const RtsIcon &icon)
{
	Point tip = { UnScaleByZoom(icon.pos.x - vp.virtual_left, vp.zoom) + vp.left, UnScaleByZoom(icon.pos.y - vp.virtual_top, vp.zoom) + vp.top };
	tip.y -= icon.stack * (GetSpriteSize(icon.sprite).height - ScaleGUITrad(RTS_ICON_TIP_HEIGHT));
	if (icon.town_name_width == 0) return tip;

	Point offset;
	const Dimension size = GetSpriteSize(icon.sprite, &offset);
	const int middle = UnScaleByZoom(icon.town_name.x - vp.virtual_left, vp.zoom) + vp.left;
	const int top = UnScaleByZoom(icon.town_name.y - vp.virtual_top, vp.zoom) + vp.top;
	const int bottom = top + GetCharacterHeight(FontSize::Normal) + WidgetDimensions::scaled.fullbevel.Vertical();
	const bool beside = std::abs(tip.x - middle) >= icon.town_name_width / 2 + static_cast<int>(size.width);
	if (!beside && tip.y > top && tip.y + offset.y < bottom) tip.y = top;
	return tip;
}

/**
 * The screen rectangle of an icon.
 * @param vp The viewport.
 * @param icon The icon.
 * @return The rectangle, including the frame of a selected squad.
 */
static Rect RtsGetIconRect(const Viewport &vp, const RtsIcon &icon)
{
	Point offset;
	const Dimension size = GetSpriteSize(icon.sprite, &offset); // Includes the offset.
	const auto [x, y] = RtsGetIconTip(vp, icon);
	const int frame = ScaleGUITrad(2);
	const int width = static_cast<int>(icon.ride != 0 ? GetSpriteSize(icon.ride).width : size.width); // The picture of the vehicle is on the right.
	return { x + offset.x - frame, y + offset.y - frame, x + width + frame, y + static_cast<int>(size.height) + frame };
}

/**
 * Redraw the place of an icon in all viewports.
 * @param icon The icon.
 */
static void RtsMarkIconDirty(const RtsIcon &icon)
{
	for (const Window *w : Window::Iterate()) {
		if (w->viewport == nullptr) continue;
		const Viewport &vp = *w->viewport;
		/* One pixel more on every side: the map may have moved by a part of a pixel since. */
		const Rect r = RtsGetIconRect(vp, icon);
		const int left = std::max(r.left - 1, vp.left);
		const int top = std::max(r.top - 1, vp.top);
		const int right = std::min(r.right + 2, vp.left + vp.width);
		const int bottom = std::min(r.bottom + 2, vp.top + vp.height);
		if (left < right && top < bottom) AddDirtyBlock(left, top, right, bottom);
	}
}

/** Bring the icons up to date with the squads. Called before every drawing of the screen. */
void RtsUpdateIcons()
{
	if (HasModalProgress()) return;
	RtsUpdateRidePaths();
	RtsUpdateArtilleryRanges();

	std::vector<RtsIcon> icons;
	icons.reserve(Squad::GetNumItems());
	std::map<VehicleID, uint8_t> riders;
	for (const Squad *sq : Squad::Iterate()) {
		const auto pos = RtsGetIconPos(sq);
		if (!pos.has_value()) continue;

		RtsIcon &icon = icons.emplace_back();
		icon.squad = sq->index;
		icon.owner = sq->owner;
		icon.sprite = SPR_RTS_ICON + (sq->IsVehicle() ? to_underlying(RtsWeapon::InfantryEnd) + to_underlying(sq->type) - 1 : to_underlying(sq->weapon));
		if (sq->owner == _local_company) icon.layer = RtsIsSquadSelected(sq->index) ? RtsIconLayer::Selected : RtsIconLayer::Own;
		if (sq->IsRiding() || (sq->ride_state != RtsRideState::None && sq->owner == _local_company)) {
			icon.ride = SPR_RTS_RIDE_ICON + (sq->ride_type == VehicleType::Train ? 0 : 1);
		}
		if (sq->IsRiding()) icon.stack = riders[sq->ride_vehicle]++;
		icon.pos = *pos;
		icon.tile = sq->GetTile();
		if (const Town *t = Town::GetIfValid(sq->town); t != nullptr) {
			icon.town_name = { t->cache.sign.center, t->cache.sign.top };
			icon.town_name_width = t->cache.sign.width_normal;
		}
	}

	/* Both lists are ordered by squad: walk through them side by side. */
	auto old_icon = _rts_icons.cbegin();
	auto new_icon = icons.cbegin();
	while (old_icon != _rts_icons.cend() || new_icon != icons.cend()) {
		if (new_icon == icons.cend() || (old_icon != _rts_icons.cend() && old_icon->squad < new_icon->squad)) {
			RtsMarkIconDirty(*old_icon++);
		} else if (old_icon == _rts_icons.cend() || new_icon->squad < old_icon->squad) {
			RtsMarkIconDirty(*new_icon++);
		} else {
			if (*old_icon != *new_icon) {
				RtsMarkIconDirty(*old_icon);
				RtsMarkIconDirty(*new_icon);
			}
			++old_icon;
			++new_icon;
		}
	}
	_rts_icons = std::move(icons);
}

/**
 * The icons in the order to draw them: the selected squads last, so they are on top.
 * @return The icons, valid until the next RtsUpdateIcons().
 */
std::vector<const RtsIcon *> RtsGetIconsInDrawOrder()
{
	std::vector<const RtsIcon *> result;
	result.reserve(_rts_icons.size());
	for (const RtsIcon &icon : _rts_icons) result.push_back(&icon);
	std::ranges::stable_sort(result, {}, &RtsIcon::layer);
	return result;
}

/**
 * Draw the icons on top of a viewport.
 * @param vp The viewport being drawn.
 */
void RtsDrawIcons(const Viewport &vp)
{
	const int frame = ScaleGUITrad(1);
	for (const RtsIcon *icon : RtsGetIconsInDrawOrder()) {
		const Rect r = RtsGetIconRect(vp, *icon);
		if (r.right < _cur_dpi->left || r.left >= _cur_dpi->left + _cur_dpi->width || r.bottom < _cur_dpi->top || r.top >= _cur_dpi->top + _cur_dpi->height) continue;

		const auto [x, y] = RtsGetIconTip(vp, *icon);
		if (icon->layer == RtsIconLayer::Selected) {
			/* A white frame around the plate, without the tip below it. */
			Point offset;
			const Dimension size = GetSpriteSize(icon->sprite, &offset);
			const int tip = ScaleGUITrad(RTS_ICON_TIP_HEIGHT);
			const int width = static_cast<int>(icon->ride != 0 ? GetSpriteSize(icon->ride).width : size.width);
			GfxFillRect(x + offset.x - frame, y + offset.y - frame, x + width - 1 + frame, y + static_cast<int>(size.height) - 1 - tip + frame, PC_WHITE);
		}
		DrawSprite(icon->sprite, RtsGetOwnerPalette(icon->owner), x, y);
		if (icon->ride != 0) DrawSprite(icon->ride, RtsGetOwnerPalette(icon->owner), x, y);
	}
}

/**
 * Draw the mark of a squad on the smallmap: a small square in the colour of the owner.
 * @param icon The icon of the squad.
 * @param x Middle of the mark on the screen.
 * @param y Middle of the mark on the screen.
 */
void RtsDrawSmallMapMark(const RtsIcon &icon, int x, int y)
{
	const int inner = ScaleGUITrad(1);
	const int outer = inner + 1;
	GfxFillRect(x - outer, y - outer, x + outer, y + outer, icon.layer == RtsIconLayer::Selected ? PC_WHITE : PC_BLACK);
	GfxFillRect(x - inner, y - inner, x + inner, y + inner, GetColourGradient(RtsGetOwnerColour(icon.owner), Shade::Light));
}

/**
 * Find the icon under a screen position.
 * @param vp The viewport.
 * @param x Screen X.
 * @param y Screen Y.
 * @param enemy Find the icon of an enemy of the local company instead of an own squad.
 * @return The squad, or SquadID::Invalid().
 */
SquadID RtsFindIconAt(const Viewport &vp, int x, int y, bool enemy)
{
	SquadID found = SquadID::Invalid();
	for (const RtsIcon *icon : RtsGetIconsInDrawOrder()) {
		if (enemy ? !RtsAreEnemies(_local_company, icon->owner) : icon->owner != _local_company) continue;
		const Rect r = RtsGetIconRect(vp, *icon);
		if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) found = icon->squad; // The last one is on top.
	}
	return found;
}

/**
 * Find the icons in a box on the screen.
 * @param vp The viewport.
 * @param box The box.
 * @return The squads whose icons have their middle in the box.
 */
std::vector<SquadID> RtsFindIconsInBox(const Viewport &vp, const Rect &box)
{
	std::vector<SquadID> result;
	for (const RtsIcon &icon : _rts_icons) {
		const Rect r = RtsGetIconRect(vp, icon);
		const int x = (r.left + r.right) / 2;
		const int y = (r.top + r.bottom) / 2;
		if (x >= box.left && x <= box.right && y >= box.top && y <= box.bottom) result.push_back(icon.squad);
	}
	return result;
}
