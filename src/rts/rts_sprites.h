/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_sprites.h Sprite numbers of the RTS units.
 *
 * The sprites come from rts.grf (built by media/baseset/rts/make_placeholders.py)
 * and are loaded at SPR_RTS_BASE. The order here must match that script.
 */

#ifndef RTS_SPRITES_H
#define RTS_SPRITES_H

#include "../table/sprites.h"
#include "rts_type.h"
#include "../direction_type.h"

/** File name of the RTS sprites, in the baseset folder. */
inline constexpr std::string_view RTS_GRF_FILENAME = "rts.grf";
/** File with the sprites of destroyed roads, tracks and bridges, built by media/baseset/rts/ways.py. */
inline constexpr std::string_view RTS_WAYS_GRF_FILENAME = "rts_ways.grf";

/** Number of frames per direction of a soldier: standing, 8 walking, aiming, shooting. */
static constexpr uint RTS_SOLDIER_FRAMES = 11;
/** Number of walking frames (frames 1 .. RTS_SOLDIER_WALK_FRAMES). */
static constexpr uint RTS_SOLDIER_WALK_FRAMES = 8;
/** Frame of a soldier aiming. */
static constexpr uint RTS_SOLDIER_AIM_FRAME = 9;
/** Frame of a soldier shooting (with muzzle flash). */
static constexpr uint RTS_SOLDIER_FIRE_FRAME = 10;
/** Number of frames of a falling soldier: hit, 2 falling, lying. */
static constexpr uint RTS_DYING_FRAMES = 4;
/** Number of ways to fall: on the back, on the face. */
static constexpr uint RTS_DYING_WAYS = 2;
/** Number of sprites of a falling person: all directions, ways and frames. */
static constexpr uint RTS_DYING_SPRITES = 8 * RTS_DYING_WAYS * RTS_DYING_FRAMES;
/** Number of different blood pools. */
static constexpr uint RTS_BLOOD_POOL_VARIANTS = 4;
/** Number of frames of a blood spurt. */
static constexpr uint RTS_BLOOD_SPURT_FRAMES = 3;
/** Number of frames of a dust puff. */
static constexpr uint RTS_DUST_FRAMES = 4;
/** Number of frames of a spark. */
static constexpr uint RTS_SPARK_FRAMES = 3;
/** Number of frames of the explosion of a shell. */
static constexpr uint RTS_EXPLOSION_FRAMES = 14;
/** Number of frames of the explosion of a vehicle. */
static constexpr uint RTS_BIG_EXPLOSION_FRAMES = 20;
/** Number of frames of a puff of smoke. */
static constexpr uint RTS_SMOKE_FRAMES = 8;
/** Number of frames of the fire on a wreck; they repeat. */
static constexpr uint RTS_FIRE_FRAMES = 6;
/** Number of frames of the flash and smoke of a gun. */
static constexpr uint RTS_GUN_FLASH_FRAMES = 6;
/** Number of different marks of burnt earth left by shells. */
static constexpr uint RTS_SCORCH_VARIANTS = 3;
/** Number of different marks of burnt earth left by vehicles. */
static constexpr uint RTS_BIG_SCORCH_VARIANTS = 2;
/** Number of frames per direction of a digging soldier. */
static constexpr uint RTS_DIGGER_FRAMES = 4;
/** Number of frames per direction of a civilian: standing, 8 walking, 8 running in panic. */
static constexpr uint RTS_CIVILIAN_FRAMES = 17;
/** Number of walking frames of a civilian (frames 1 .. RTS_CIVILIAN_WALK_FRAMES). */
static constexpr uint RTS_CIVILIAN_WALK_FRAMES = 8;
/** First frame of a civilian running in panic (8 frames). */
static constexpr uint RTS_CIVILIAN_RUN_FRAME = 9;
/** Number of bodies of civilians (man with a hat, woman, man with a cap, woman with a headscarf). */
static constexpr uint RTS_CIVILIAN_BODIES = 4;
/** Number of pictures of a military building: two of the construction site, and the finished building. */
static constexpr uint RTS_BUILDING_STAGES = 3;
/** Height of the tip at the bottom of an icon, in pixels of the interface. */
static constexpr int RTS_ICON_TIP_HEIGHT = 4;
/** Number of kinds of vehicles. */
static constexpr uint RTS_VEHICLE_TYPES = to_underlying(RtsUnitType::End) - 1;
/** Number of icons of vehicles: a train has a single one. */
static constexpr uint RTS_VEHICLE_ICONS = to_underlying(RtsUnitType::Train);

/**
 * First soldier sprite (sprite 0 of rts.grf is the sprite count).
 * Add (weapon * 8 + direction) * RTS_SOLDIER_FRAMES + frame.
 */
static constexpr SpriteID SPR_RTS_SOLDIER = SPR_RTS_BASE + 1;
/** Ring drawn under the feet of selected soldiers. */
static constexpr SpriteID SPR_RTS_SELECTION_RING = SPR_RTS_SOLDIER + to_underlying(RtsWeapon::InfantryEnd) * 8 * RTS_SOLDIER_FRAMES;
/** Flag drawn at the destination of a selected squad. */
static constexpr SpriteID SPR_RTS_DEST_FLAG = SPR_RTS_SELECTION_RING + 1;
/** Falling soldier. Add (direction * RTS_DYING_WAYS + way) * RTS_DYING_FRAMES + frame. */
static constexpr SpriteID SPR_RTS_DYING = SPR_RTS_DEST_FLAG + 1;
/** Blood pools under bodies. Add the variant. */
static constexpr SpriteID SPR_RTS_BLOOD_POOL = SPR_RTS_DYING + RTS_DYING_SPRITES;
/** Blood spurt of a hit soldier. Add the frame. */
static constexpr SpriteID SPR_RTS_BLOOD_SPURT = SPR_RTS_BLOOD_POOL + RTS_BLOOD_POOL_VARIANTS;
/** Dust of a bullet hitting the ground. Add the frame. */
static constexpr SpriteID SPR_RTS_DUST = SPR_RTS_BLOOD_SPURT + RTS_BLOOD_SPURT_FRAMES;
/** Spark of a bullet hitting a building or vehicle. Add the frame. */
static constexpr SpriteID SPR_RTS_SPARK = SPR_RTS_DUST + RTS_DUST_FRAMES;
/** Marker above the squad that the selected squads attack. */
static constexpr SpriteID SPR_RTS_ATTACK_MARKER = SPR_RTS_SPARK + RTS_SPARK_FRAMES;
/** Digging soldier. Add direction * RTS_DIGGER_FRAMES + frame. */
static constexpr SpriteID SPR_RTS_DIGGER = SPR_RTS_ATTACK_MARKER + 1;
/** Earth around a trench; several are drawn along the trench line. */
static constexpr SpriteID SPR_RTS_TRENCH_BANK = SPR_RTS_DIGGER + 8 * RTS_DIGGER_FRAMES;
/** Pit of a trench, drawn on top of the earth. */
static constexpr SpriteID SPR_RTS_TRENCH_PIT = SPR_RTS_TRENCH_BANK + 1;
/** Earth drawn in front of a soldier standing in a trench. */
static constexpr SpriteID SPR_RTS_TRENCH_PARAPET = SPR_RTS_TRENCH_PIT + 1;

/** Civilians. Add ((body * 8) + direction) * RTS_CIVILIAN_FRAMES + frame; odd bodies are women. */
static constexpr SpriteID SPR_RTS_CIVILIAN = SPR_RTS_TRENCH_PARAPET + 1;
/** Falling civilians. Add body * RTS_DYING_SPRITES, and the same as for a falling soldier. */
static constexpr SpriteID SPR_RTS_CIVILIAN_DYING = SPR_RTS_CIVILIAN + RTS_CIVILIAN_BODIES * 8 * RTS_CIVILIAN_FRAMES;
/** Hulls of vehicles. Add RtsVehicleSprite(type, direction). */
static constexpr SpriteID SPR_RTS_HULL = SPR_RTS_CIVILIAN_DYING + RTS_CIVILIAN_BODIES * RTS_DYING_SPRITES;
/** Turrets of vehicles, drawn on top of the hull. Add RtsVehicleSprite(type, direction). */
static constexpr SpriteID SPR_RTS_TURRET = SPR_RTS_HULL + RTS_VEHICLE_TYPES * 8;
/** Burnt out vehicles. Add RtsVehicleSprite(type, direction). */
static constexpr SpriteID SPR_RTS_WRECK = SPR_RTS_TURRET + RTS_VEHICLE_TYPES * 8;
/** Ring drawn under selected vehicles. */
static constexpr SpriteID SPR_RTS_VEHICLE_RING = SPR_RTS_WRECK + RTS_VEHICLE_TYPES * 8;
/** Flag in the centre of a town, in the colours of the company that holds it. */
static constexpr SpriteID SPR_RTS_TOWN_FLAG = SPR_RTS_VEHICLE_RING + 1;
/** Military buildings. Add building type * RTS_BUILDING_STAGES + stage. */
static constexpr SpriteID SPR_RTS_BUILDING = SPR_RTS_TOWN_FLAG + 1;
/**
 * Icons above the squads and vehicles, in the size of the interface; the anchor is the tip at the bottom.
 * Add the weapon for infantry, or RtsWeapon::InfantryEnd + type - 1 for a vehicle.
 */
static constexpr SpriteID SPR_RTS_ICON = SPR_RTS_BUILDING + to_underlying(RtsBuildingType::End) * RTS_BUILDING_STAGES;
/** What a squad rides on, drawn right of its icon at the same anchor: train, road vehicle. */
static constexpr SpriteID SPR_RTS_RIDE_ICON = SPR_RTS_ICON + to_underlying(RtsWeapon::InfantryEnd) + RTS_VEHICLE_ICONS;
/** Explosion of a shell or rocket. Add the frame. */
static constexpr SpriteID SPR_RTS_EXPLOSION = SPR_RTS_RIDE_ICON + 2;
/** Explosion of a vehicle. Add the frame. */
static constexpr SpriteID SPR_RTS_BIG_EXPLOSION = SPR_RTS_EXPLOSION + RTS_EXPLOSION_FRAMES;
/** Puff of smoke rising from a wreck. Add the frame. */
static constexpr SpriteID SPR_RTS_SMOKE = SPR_RTS_BIG_EXPLOSION + RTS_BIG_EXPLOSION_FRAMES;
/** Fire on a wreck. Add the frame. */
static constexpr SpriteID SPR_RTS_FIRE = SPR_RTS_SMOKE + RTS_SMOKE_FRAMES;
/** Flash and smoke at the muzzle of a gun. Add the frame. */
static constexpr SpriteID SPR_RTS_GUN_FLASH = SPR_RTS_FIRE + RTS_FIRE_FRAMES;
/** Burnt earth, first the marks of shells, then those of vehicles. Add the variant. */
static constexpr SpriteID SPR_RTS_SCORCH = SPR_RTS_GUN_FLASH + RTS_GUN_FLASH_FRAMES;
/** One after the last sprite of rts.grf. */
static constexpr SpriteID SPR_RTS_END = SPR_RTS_SCORCH + RTS_SCORCH_VARIANTS + RTS_BIG_SCORCH_VARIANTS;

/**
 * Number of a vehicle sprite within its group.
 * @param type The kind of vehicle.
 * @param dir The direction.
 * @return Offset to the first sprite of the group.
 */
inline uint RtsVehicleSprite(RtsUnitType type, Direction dir)
{
	return (to_underlying(type) - 1) * 8 + to_underlying(dir);
}

/** The sprites of rts_ways.grf, in the order of the file. */
enum class RtsRuinSprite : uint8_t {
	Crater, ///< Crater in a road, or in tracks with curves.
	RailCraterX, ///< Crater with bent rails, along X.
	RailCraterY, ///< Crater with bent rails, along Y.
	Rubble, ///< What is left of a bridge on land.
	Debris1, ///< What is left of a span of a bridge in the water.
	Debris2, ///< The same, another span.
	Debris3, ///< The same, another span.
	End, ///< End marker.
};

/** Where rts_ways.grf is loaded: at the end of the reserved sprites, so rts.grf can grow. */
static constexpr SpriteID SPR_RTS_WAYS_BASE = SPR_RTS_BASE + RTS_SPRITE_COUNT - 16;
/** Destroyed roads, tracks and bridges (sprite 0 of the file is the sprite count). Add an #RtsRuinSprite. */
static constexpr SpriteID SPR_RTS_RUIN = SPR_RTS_WAYS_BASE + 1;

static_assert(SPR_RTS_END <= SPR_RTS_WAYS_BASE);
static_assert(SPR_RTS_RUIN + to_underlying(RtsRuinSprite::End) <= SPR_RTS_BASE + RTS_SPRITE_COUNT);

#endif /* RTS_SPRITES_H */
