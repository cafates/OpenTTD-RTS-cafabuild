/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_effects.h Visual effects of the fighting: bullets, blood, dust, explosions, bodies.
 *
 * These are only pictures. They are not saved, not part of the network sync check, and
 * nothing in the game depends on them. The game loop creates them, but they live in a
 * list of their own and may only use InteractiveRandom().
 */

#ifndef RTS_EFFECTS_H
#define RTS_EFFECTS_H

#include "rts_type.h"
#include "../gfx_type.h"
#include "../viewport_type.h"

/** Kinds of short visual effects at a point. */
enum class RtsEffectType : uint8_t {
	Dust, ///< A bullet hits the ground or trees.
	Spark, ///< A bullet hits a building or a vehicle.
	BloodSpurt, ///< A bullet hits a soldier.
	BloodPool, ///< Blood on the ground under a body.
	Body, ///< A soldier falls and lies on the ground.
	Tracer, ///< A bullet flying.
	Explosion, ///< A shell or rocket blows up.
	BigExplosion, ///< A vehicle blows up.
	Smoke, ///< Smoke rising from a wreck.
	GunFlash, ///< Flash and smoke at the muzzle of a gun of a vehicle.
	Scorch, ///< Burnt earth where something blew up.
};

void RtsAddTracer(int32_t x1, int32_t y1, int32_t x2, int32_t y2);
void RtsAddImpact(RtsEffectType type, int32_t x, int32_t y, uint16_t delay);
void RtsAddCollapse(TileIndex tile);
void RtsAddBody(int32_t x, int32_t y, Direction dir, Owner owner, uint16_t delay);
void RtsAddCivilianBody(int32_t x, int32_t y, Direction dir, uint8_t look, uint16_t delay);
uint16_t RtsBulletTravelTicks(int64_t distance);

void RtsEffectsTick();
void RtsClearEffects();
void RtsEffectsAddToViewport(const DrawPixelInfo *dpi);
void RtsEffectsDrawOverlay(const Viewport &vp);

#endif /* RTS_EFFECTS_H */
