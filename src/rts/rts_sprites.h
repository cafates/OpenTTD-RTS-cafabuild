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

/** File name of the RTS sprites, in the baseset folder. */
inline constexpr std::string_view RTS_GRF_FILENAME = "rts.grf";

/** Number of animation frames per direction of a soldier: standing + walk cycle. */
static constexpr uint RTS_SOLDIER_FRAMES = 5;
/** Number of walking frames (frames 1 .. RTS_SOLDIER_WALK_FRAMES). */
static constexpr uint RTS_SOLDIER_WALK_FRAMES = 4;

/** First soldier sprite (sprite 0 of rts.grf is the sprite count). Add direction * RTS_SOLDIER_FRAMES + frame. */
static constexpr SpriteID SPR_RTS_SOLDIER = SPR_RTS_BASE + 1;
/** Ring drawn under the feet of selected soldiers. */
static constexpr SpriteID SPR_RTS_SELECTION_RING = SPR_RTS_SOLDIER + 8 * RTS_SOLDIER_FRAMES;
/** Flag drawn at the destination of a selected squad. */
static constexpr SpriteID SPR_RTS_DEST_FLAG = SPR_RTS_SELECTION_RING + 1;

static_assert(SPR_RTS_DEST_FLAG < SPR_RTS_BASE + RTS_SPRITE_COUNT);

#endif /* RTS_SPRITES_H */
