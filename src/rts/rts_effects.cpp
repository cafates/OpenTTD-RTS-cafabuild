/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_effects.cpp Visual effects of the fighting: bullets, blood, dust, bodies.
 *
 * Only pictures: see rts_effects.h. They age with the game ticks, so they stop when the
 * game is paused, but they are not saved: after loading a game the battlefield is clean.
 */

#include "../stdafx.h"
#include "../core/random_func.hpp"
#include "../gfx_func.h"
#include "../landscape.h"
#include "../map_func.h"
#include "../palette_func.h"
#include "../viewport_func.h"
#include "../zoom_func.h"
#include "../tile_map.h"
#include "../network/network.h"
#include "rts_civilian.h"
#include "rts_effects.h"
#include "rts_gui.h"
#include "rts_sprites.h"
#include "rts_unit.h"

#include "../safeguards.h"

/** Size of a world pixel in viewport coordinates, as a signed number. */
static constexpr int RTS_ZB = static_cast<int>(ZOOM_BASE);

/** Speed of a bullet on screen, in RTS units per tick (a tile per tick). */
static constexpr int RTS_BULLET_SPEED = RTS_TILE_UNITS;
/** Length of the streak of a flying bullet, in RTS units (4 world pixels). */
static constexpr int RTS_TRACER_LENGTH = 64;
/** Height of the flying bullets above the ground, in world pixels. */
static constexpr int RTS_TRACER_HEIGHT = 6;
/** Bodies stay this many ticks (about 100 seconds). */
static constexpr uint16_t RTS_BODY_LIFE = 3700;
/** Ticks per frame of a falling soldier. */
static constexpr uint16_t RTS_DYING_FRAME_TICKS = 4;
/** At most this many bodies (and as many blood pools) at the same time; the oldest disappear first. */
static constexpr uint RTS_MAX_BODIES = 300;
/** At most this many effects at the same time. */
static constexpr size_t RTS_MAX_EFFECTS = 4000;

/** Burnt earth stays this many ticks (about 100 seconds). */
static constexpr uint16_t RTS_SCORCH_LIFE = 3700;
/** At most this many marks of burnt earth at the same time; the oldest disappear first. */
static constexpr uint RTS_MAX_SCORCHES = 200;
/** Ticks per frame of the explosion of a shell. */
static constexpr uint16_t RTS_EXPLOSION_FRAME_TICKS = 3;
/** Ticks per frame of the explosion of a vehicle. */
static constexpr uint16_t RTS_BIG_EXPLOSION_FRAME_TICKS = 3;
/** Ticks per frame of a puff of smoke. */
static constexpr uint16_t RTS_SMOKE_FRAME_TICKS = 11;
/** Ticks per frame of the flash of a gun. */
static constexpr uint16_t RTS_GUN_FLASH_FRAME_TICKS = 3;
/** Number of puffs of smoke that rise from the ruin of a house. */
static constexpr uint RTS_RUIN_SMOKE_PUFFS = 40;
/** Ticks between two puffs of smoke of a ruin. */
static constexpr uint RTS_RUIN_SMOKE_INTERVAL = 18;
/** Height of the gun of a vehicle above the ground, in world pixels. */
static constexpr int RTS_GUN_HEIGHT = 7;

/** One visual effect. */
struct RtsEffect {
	RtsEffectType type; ///< Kind of effect.
	uint8_t variant = 0; ///< Direction and way to fall of a body, variant of a blood pool or burnt earth, drift of smoke.
	PaletteID pal = PAL_NONE; ///< Palette (company colour of a body).
	SpriteID sprite = 0; ///< First sprite of a falling soldier or civilian (direction 0, frame 0).
	uint16_t delay = 0; ///< Ticks before it appears.
	uint16_t age = 0; ///< Ticks since it appeared.
	int32_t x = 0; ///< X in RTS units (start of a tracer).
	int32_t y = 0; ///< Y in RTS units (start of a tracer).
	int32_t z = 0; ///< Height of the ground in world pixels (at the start of a tracer).
	int32_t x2 = 0; ///< X of the end of a tracer.
	int32_t y2 = 0; ///< Y of the end of a tracer.
	int32_t z2 = 0; ///< Height of the ground at the end of a tracer.
	Rect coord{INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN}; ///< Area on screen (viewport coordinates) it covers now.
};

/** All effects, in no particular order. */
static std::vector<RtsEffect> _rts_effects;

/**
 * Number of ticks an effect lives after it appeared.
 * @param e The effect.
 * @return Life time in ticks.
 */
static uint16_t RtsEffectLife(const RtsEffect &e)
{
	switch (e.type) {
		case RtsEffectType::Dust: return RTS_DUST_FRAMES * 3;
		case RtsEffectType::Spark: return RTS_SPARK_FRAMES * 2;
		case RtsEffectType::BloodSpurt: return RTS_BLOOD_SPURT_FRAMES * 3;
		case RtsEffectType::Explosion: return RTS_EXPLOSION_FRAMES * RTS_EXPLOSION_FRAME_TICKS;
		case RtsEffectType::BigExplosion: return RTS_BIG_EXPLOSION_FRAMES * RTS_BIG_EXPLOSION_FRAME_TICKS;
		case RtsEffectType::Smoke: return RTS_SMOKE_FRAMES * RTS_SMOKE_FRAME_TICKS;
		case RtsEffectType::GunFlash: return RTS_GUN_FLASH_FRAMES * RTS_GUN_FLASH_FRAME_TICKS;
		case RtsEffectType::Scorch: return RTS_SCORCH_LIFE;
		case RtsEffectType::BloodPool:
		case RtsEffectType::Body: return RTS_BODY_LIFE;
		case RtsEffectType::Tracer: {
			int64_t len = RtsIntSqrt(static_cast<uint64_t>(RtsDistanceSquared(e.x, e.y, e.x2, e.y2)));
			return static_cast<uint16_t>((len + RTS_TRACER_LENGTH) / RTS_BULLET_SPEED + 1);
		}
	}
	NOT_REACHED();
}

/**
 * Should the effect be drawn again in this tick (its picture changes)?
 * @param e The effect.
 * @return \c true if it changes.
 */
static bool RtsEffectChanges(const RtsEffect &e)
{
	switch (e.type) {
		case RtsEffectType::Body: return e.age <= RTS_DYING_FRAME_TICKS * (RTS_DYING_FRAMES - 1);
		case RtsEffectType::Scorch:
		case RtsEffectType::BloodPool: return false;
		default: return true;
	}
}

/**
 * Position of the tracer's streak at its current age.
 * @param e The tracer.
 * @param[out] head Head of the streak in viewport coordinates.
 * @param[out] tail Tail of the streak in viewport coordinates.
 */
static void RtsTracerPoints(const RtsEffect &e, Point &head, Point &tail)
{
	const int64_t dx = e.x2 - e.x;
	const int64_t dy = e.y2 - e.y;
	const int64_t len = std::max<int64_t>(1, RtsIntSqrt(static_cast<uint64_t>(dx * dx + dy * dy)));
	const int64_t dh = std::min<int64_t>(len, static_cast<int64_t>(e.age + 1) * RTS_BULLET_SPEED);
	const int64_t dt = std::max<int64_t>(0, dh - RTS_TRACER_LENGTH);

	auto point = [&](int64_t d) {
		int32_t x = e.x + static_cast<int32_t>(dx * d / len);
		int32_t y = e.y + static_cast<int32_t>(dy * d / len);
		int32_t z = e.z + static_cast<int32_t>((e.z2 - e.z) * d / len) + RTS_TRACER_HEIGHT;
		return RtsToScreen(x, y, z * RTS_SUBPIXELS);
	};
	head = point(dh);
	tail = point(dt);
}

/**
 * Area on screen of an effect, in viewport coordinates.
 * @param e The effect.
 * @return The area.
 */
static Rect RtsEffectArea(const RtsEffect &e)
{
	if (e.type == RtsEffectType::Tracer) {
		Point head, tail;
		RtsTracerPoints(e, head, tail);
		return { std::min(head.x, tail.x) - RTS_ZB, std::min(head.y, tail.y) - RTS_ZB, std::max(head.x, tail.x) + RTS_ZB, std::max(head.y, tail.y) + RTS_ZB };
	}
	Point pt = RtsToScreen(e.x, e.y, e.z * RTS_SUBPIXELS);
	if (e.type == RtsEffectType::Explosion || e.type == RtsEffectType::BigExplosion || e.type == RtsEffectType::Smoke) {
		return { pt.x - 40 * RTS_ZB, pt.y - 70 * RTS_ZB, pt.x + 40 * RTS_ZB, pt.y + 20 * RTS_ZB };
	}
	return { pt.x - 26 * RTS_ZB, pt.y - 24 * RTS_ZB, pt.x + 26 * RTS_ZB, pt.y + 16 * RTS_ZB };
}

/**
 * Redraw the area of an effect.
 * @param e The effect.
 */
static void RtsMarkEffectDirty(const RtsEffect &e)
{
	if (e.coord.left > e.coord.right) return;
	MarkAllViewportsDirty(e.coord.left, e.coord.top, e.coord.right, e.coord.bottom);
}

/**
 * Recompute the area of an effect and redraw the old and the new area.
 * @param e The effect.
 */
static void RtsUpdateEffectArea(RtsEffect &e)
{
	RtsMarkEffectDirty(e);
	e.coord = RtsEffectArea(e);
	RtsMarkEffectDirty(e);
}

/**
 * Are effects shown at all? Not on a dedicated server, nobody would see them.
 * @return \c true if effects should be made.
 */
static bool RtsShowEffects()
{
	return !_network_dedicated;
}

/**
 * Add an effect to the list.
 * @param e The effect.
 */
static void RtsAddEffect(RtsEffect &&e)
{
	if (_rts_effects.size() >= RTS_MAX_EFFECTS) return;
	if (e.delay == 0) e.coord = RtsEffectArea(e);
	RtsMarkEffectDirty(e);
	_rts_effects.push_back(std::move(e));
}

/**
 * Time a bullet needs to fly a distance on screen, so the hit shows when the bullet arrives.
 * @param distance The distance in RTS units.
 * @return Ticks.
 */
uint16_t RtsBulletTravelTicks(int64_t distance)
{
	return static_cast<uint16_t>(std::clamp<int64_t>(distance / RTS_BULLET_SPEED, 0, 100));
}

/**
 * Show a flying bullet.
 * @param x1 X of the shooter in RTS units.
 * @param y1 Y of the shooter in RTS units.
 * @param x2 X where the bullet ends in RTS units.
 * @param y2 Y where the bullet ends in RTS units.
 */
void RtsAddTracer(int32_t x1, int32_t y1, int32_t x2, int32_t y2)
{
	if (!RtsShowEffects()) return;
	RtsEffect e{RtsEffectType::Tracer};
	e.x = x1;
	e.y = y1;
	e.z = RtsGroundHeight(x1, y1) / RTS_SUBPIXELS;
	e.x2 = x2;
	e.y2 = y2;
	e.z2 = RtsGroundHeight(x2, y2) / RTS_SUBPIXELS;
	RtsAddEffect(std::move(e));
}

/**
 * Can the earth of a tile be burnt? Not on water, and not where a house or a station stands.
 * @param x X in RTS units.
 * @param y Y in RTS units.
 * @return \c true if marks of an explosion show there.
 */
static bool RtsShowsScorch(int32_t x, int32_t y)
{
	const uint tx = x / RTS_TILE_UNITS;
	const uint ty = y / RTS_TILE_UNITS;
	if (tx >= Map::SizeX() || ty >= Map::SizeY()) return false;
	const TileType type = GetTileType(TileXY(tx, ty));
	return type == TileType::Clear || type == TileType::Trees || type == TileType::Road || type == TileType::Railway;
}

/**
 * Leave burnt earth where something blew up.
 * @param x X in RTS units.
 * @param y Y in RTS units.
 * @param big Was it a vehicle?
 * @param delay Ticks until it shows.
 */
static void RtsAddScorch(int32_t x, int32_t y, bool big, uint16_t delay)
{
	if (!RtsShowsScorch(x, y)) return;

	uint count = 0;
	RtsEffect *oldest = nullptr;
	for (RtsEffect &e : _rts_effects) {
		if (e.type != RtsEffectType::Scorch) continue;
		count++;
		if (oldest == nullptr || e.age > oldest->age) oldest = &e;
	}
	if (count >= RTS_MAX_SCORCHES && oldest != nullptr) oldest->age = RTS_SCORCH_LIFE; // Expires in the next tick.

	RtsEffect e{RtsEffectType::Scorch};
	e.x = x;
	e.y = y;
	e.z = RtsGroundHeight(x, y) / RTS_SUBPIXELS;
	e.variant = static_cast<uint8_t>(big ? RTS_SCORCH_VARIANTS + InteractiveRandomRange(RTS_BIG_SCORCH_VARIANTS) : InteractiveRandomRange(RTS_SCORCH_VARIANTS));
	e.delay = delay + 4; // Behind the flash.
	RtsAddEffect(std::move(e));
}

/**
 * Show where a bullet hit.
 * @param type Dust, Spark, BloodSpurt, Explosion, BigExplosion, Smoke or GunFlash.
 * @param x X in RTS units.
 * @param y Y in RTS units.
 * @param delay Ticks until the bullet arrives.
 */
void RtsAddImpact(RtsEffectType type, int32_t x, int32_t y, uint16_t delay)
{
	if (!RtsShowEffects()) return;
	RtsEffect e{type};
	e.x = x;
	e.y = y;
	e.z = RtsGroundHeight(x, y) / RTS_SUBPIXELS;
	e.delay = delay;
	if (type == RtsEffectType::Smoke) e.variant = static_cast<uint8_t>(InteractiveRandomRange(5));
	RtsAddEffect(std::move(e));

	if (type == RtsEffectType::Explosion || type == RtsEffectType::BigExplosion) RtsAddScorch(x, y, type == RtsEffectType::BigExplosion, delay);
}

/**
 * Show a house or military building collapsing on a tile: an explosion, and smoke from the ruin for a while.
 * @param tile The tile, already cleared.
 */
void RtsAddCollapse(TileIndex tile)
{
	if (!RtsShowEffects()) return;
	const int32_t x = TileX(tile) * RTS_TILE_UNITS;
	const int32_t y = TileY(tile) * RTS_TILE_UNITS;
	auto somewhere = []() { return RTS_TILE_UNITS / 4 + static_cast<int32_t>(InteractiveRandomRange(RTS_TILE_UNITS / 2)); };

	/* The tiles of a big building do not blow up in step. */
	RtsAddImpact(RtsEffectType::BigExplosion, x + RTS_TILE_UNITS / 2, y + RTS_TILE_UNITS / 2, static_cast<uint16_t>(InteractiveRandomRange(16)));
	for (uint i = 0; i < RTS_RUIN_SMOKE_PUFFS; i++) {
		RtsAddImpact(RtsEffectType::Smoke, x + somewhere(), y + somewhere(), static_cast<uint16_t>(20 + i * RTS_RUIN_SMOKE_INTERVAL + InteractiveRandomRange(RTS_RUIN_SMOKE_INTERVAL)));
	}
}

/**
 * Show somebody falling, and the body and blood afterwards.
 * @param x X in RTS units.
 * @param y Y in RTS units.
 * @param dir Direction the person looked.
 * @param sprite First sprite of the falling person (direction 0, frame 0).
 * @param pal Palette of the clothes.
 * @param delay Ticks until it shows.
 */
static void RtsAddFallingPerson(int32_t x, int32_t y, Direction dir, SpriteID sprite, PaletteID pal, uint16_t delay)
{
	if (!RtsShowEffects()) return;

	/* Too many bodies: the oldest ones disappear. */
	uint bodies = 0;
	RtsEffect *oldest_body = nullptr;
	RtsEffect *oldest_pool = nullptr;
	for (RtsEffect &e : _rts_effects) {
		if (e.type == RtsEffectType::Body) {
			bodies++;
			if (oldest_body == nullptr || e.age > oldest_body->age) oldest_body = &e;
		} else if (e.type == RtsEffectType::BloodPool) {
			if (oldest_pool == nullptr || e.age > oldest_pool->age) oldest_pool = &e;
		}
	}
	if (bodies >= RTS_MAX_BODIES) {
		/* Let them expire in the next tick. */
		if (oldest_body != nullptr) oldest_body->age = RTS_BODY_LIFE;
		if (oldest_pool != nullptr) oldest_pool->age = RTS_BODY_LIFE;
	}

	int32_t z = RtsGroundHeight(x, y) / RTS_SUBPIXELS;

	RtsEffect pool{RtsEffectType::BloodPool};
	pool.x = x;
	pool.y = y;
	pool.z = z;
	pool.variant = static_cast<uint8_t>(InteractiveRandomRange(RTS_BLOOD_POOL_VARIANTS));
	pool.delay = delay + RTS_DYING_FRAME_TICKS * (RTS_DYING_FRAMES - 1) + 4;
	RtsAddEffect(std::move(pool));

	RtsEffect body{RtsEffectType::Body};
	body.x = x;
	body.y = y;
	body.z = z;
	body.variant = static_cast<uint8_t>((to_underlying(dir) & 7) * RTS_DYING_WAYS + InteractiveRandomRange(RTS_DYING_WAYS));
	body.sprite = sprite;
	body.pal = pal;
	body.delay = delay;
	RtsAddEffect(std::move(body));
}

/**
 * Show a soldier falling, and his body and blood afterwards.
 * @param x X in RTS units.
 * @param y Y in RTS units.
 * @param dir Direction the soldier looked.
 * @param owner Owner of the soldier, for the colour of the uniform.
 * @param delay Ticks until it shows.
 */
void RtsAddBody(int32_t x, int32_t y, Direction dir, Owner owner, uint16_t delay)
{
	if (!RtsShowEffects()) return;
	RtsAddFallingPerson(x, y, dir, SPR_RTS_DYING, RtsGetOwnerPalette(owner), delay);
}

/**
 * Show a civilian falling, and the body and blood afterwards.
 * @param x X in RTS units.
 * @param y Y in RTS units.
 * @param dir Direction the civilian looked.
 * @param look Look of the civilian (body and clothes).
 * @param delay Ticks until it shows.
 */
void RtsAddCivilianBody(int32_t x, int32_t y, Direction dir, uint8_t look, uint16_t delay)
{
	if (!RtsShowEffects()) return;
	RtsAddFallingPerson(x, y, dir, SPR_RTS_CIVILIAN_DYING + RtsGetCivilianBody(look) * RTS_DYING_SPRITES, RtsGetCivilianPalette(look), delay);
}

/** Remove all effects, e.g. when another game is loaded. */
void RtsClearEffects()
{
	_rts_effects.clear();
}

/** Let the effects age by one tick. Called from the game loop. */
void RtsEffectsTick()
{
	for (size_t i = 0; i < _rts_effects.size();) {
		RtsEffect &e = _rts_effects[i];
		if (e.delay > 0) {
			if (--e.delay == 0) RtsUpdateEffectArea(e);
			i++;
			continue;
		}

		if (e.age < UINT16_MAX) e.age++;
		if (e.age >= RtsEffectLife(e)) {
			RtsMarkEffectDirty(e);
			e = std::move(_rts_effects.back());
			_rts_effects.pop_back();
			continue;
		}
		if (RtsEffectChanges(e)) RtsUpdateEffectArea(e);
		i++;
	}
}

/**
 * Add the effects that are sprites on the map to a part of a viewport being drawn.
 * @param dpi Area being drawn, in viewport coordinates.
 */
void RtsEffectsAddToViewport(const DrawPixelInfo *dpi)
{
	if (_rts_effects.empty()) return;

	const int l = dpi->left;
	const int t = dpi->top;
	const int r = dpi->left + dpi->width;
	const int b = dpi->top + dpi->height;

	/* Things lying on the ground sort below the soldiers standing on them; a body lies on its blood, the blood on burnt earth. */
	static const SpriteBounds scorch_bounds{{-1, -1, -1}, {2, 2, 1}, {1, 1, 1}};
	static const SpriteBounds flat_bounds{{-1, -1, 0}, {2, 2, 1}, {1, 1, 0}};
	static const SpriteBounds body_bounds{{-1, -1, 1}, {2, 2, 1}, {1, 1, -1}};
	static const SpriteBounds standing_bounds{{-1, -1, 0}, {2, 2, 10}, {1, 1, 0}};
	static const SpriteBounds air_bounds{{-1, -1, 0}, {2, 2, 2}, {1, 1, 0}};

	for (const RtsEffect &e : _rts_effects) {
		if (e.delay > 0 || e.type == RtsEffectType::Tracer) continue;
		if (e.coord.right < l || e.coord.left > r || e.coord.bottom < t || e.coord.top > b) continue;

		const int wx = e.x / RTS_SUBPIXELS;
		const int wy = e.y / RTS_SUBPIXELS;
		switch (e.type) {
			case RtsEffectType::Dust:
				AddSortableSpriteToDraw(SPR_RTS_DUST + std::min<uint>(e.age / 3, RTS_DUST_FRAMES - 1), PAL_NONE, wx, wy, e.z, air_bounds);
				break;

			case RtsEffectType::Spark:
				AddSortableSpriteToDraw(SPR_RTS_SPARK + std::min<uint>(e.age / 2, RTS_SPARK_FRAMES - 1), PAL_NONE, wx, wy, e.z, air_bounds);
				break;

			case RtsEffectType::Explosion:
				AddSortableSpriteToDraw(SPR_RTS_EXPLOSION + std::min<uint>(e.age / RTS_EXPLOSION_FRAME_TICKS, RTS_EXPLOSION_FRAMES - 1), PAL_NONE, wx, wy, e.z, air_bounds);
				break;

			case RtsEffectType::BigExplosion:
				AddSortableSpriteToDraw(SPR_RTS_BIG_EXPLOSION + std::min<uint>(e.age / RTS_BIG_EXPLOSION_FRAME_TICKS, RTS_BIG_EXPLOSION_FRAMES - 1), PAL_NONE, wx, wy, e.z, air_bounds);
				break;

			case RtsEffectType::Smoke:
				/* Rises slowly from the top of the wreck, a bit to the left or right. */
				AddSortableSpriteToDrawShifted(SPR_RTS_SMOKE + std::min<uint>(e.age / RTS_SMOKE_FRAME_TICKS, RTS_SMOKE_FRAMES - 1), PAL_NONE, wx, wy, e.z + 12 + e.age / 3, air_bounds, { (static_cast<int>(e.variant) - 2) * e.age * RTS_ZB / 24, 0 });
				break;

			case RtsEffectType::GunFlash:
				AddSortableSpriteToDraw(SPR_RTS_GUN_FLASH + std::min<uint>(e.age / RTS_GUN_FLASH_FRAME_TICKS, RTS_GUN_FLASH_FRAMES - 1), PAL_NONE, wx, wy, e.z + RTS_GUN_HEIGHT, air_bounds);
				break;

			case RtsEffectType::Scorch:
				/* A house may have been built on it. */
				if (RtsShowsScorch(e.x, e.y)) AddSortableSpriteToDraw(SPR_RTS_SCORCH + e.variant, PAL_NONE, wx, wy, e.z, scorch_bounds);
				break;

			case RtsEffectType::BloodSpurt:
				AddSortableSpriteToDraw(SPR_RTS_BLOOD_SPURT + std::min<uint>(e.age / 3, RTS_BLOOD_SPURT_FRAMES - 1), PAL_NONE, wx, wy, e.z, air_bounds);
				break;

			case RtsEffectType::BloodPool:
				AddSortableSpriteToDraw(SPR_RTS_BLOOD_POOL + e.variant, PAL_NONE, wx, wy, e.z, flat_bounds);
				break;

			case RtsEffectType::Body: {
				uint frame = std::min<uint>(e.age / RTS_DYING_FRAME_TICKS, RTS_DYING_FRAMES - 1);
				const SpriteBounds &bounds = (frame == RTS_DYING_FRAMES - 1) ? body_bounds : standing_bounds;
				AddSortableSpriteToDraw(e.sprite + e.variant * RTS_DYING_FRAMES + frame, e.pal, wx, wy, e.z, bounds);
				break;
			}

			default: break;
		}
	}
}

/**
 * Draw the flying bullets on top of a viewport. Called with _cur_dpi in screen coordinates.
 * @param vp The viewport being drawn.
 */
void RtsEffectsDrawOverlay(const Viewport &vp)
{
	for (const RtsEffect &e : _rts_effects) {
		if (e.type != RtsEffectType::Tracer) continue;
		if (e.coord.right < vp.virtual_left || e.coord.left > vp.virtual_left + vp.virtual_width ||
				e.coord.bottom < vp.virtual_top || e.coord.top > vp.virtual_top + vp.virtual_height) continue;

		Point head, tail;
		RtsTracerPoints(e, head, tail);
		auto to_screen = [&vp](Point p) {
			return Point{ UnScaleByZoom(p.x - vp.virtual_left, vp.zoom) + vp.left, UnScaleByZoom(p.y - vp.virtual_top, vp.zoom) + vp.top };
		};
		Point h = to_screen(head);
		Point tl = to_screen(tail);
		int width = vp.zoom < ZoomLevel::Normal ? 2 : 1;
		/* Bright in front, darker behind. */
		const Point middle{(tl.x + h.x) / 2, (tl.y + h.y) / 2};
		GfxDrawLine(tl.x, tl.y, middle.x, middle.y, PC_ORANGE, width);
		GfxDrawLine(middle.x, middle.y, h.x, h.y, PC_LIGHT_YELLOW, width);
	}
}
