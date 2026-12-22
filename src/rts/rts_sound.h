/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_sound.h Sounds of the fighting.
 *
 * Like the visual effects, sounds are not part of the game state: they are not saved, not in
 * the network sync check, nothing in the game depends on them, and they may only use InteractiveRandom().
 */

#ifndef RTS_SOUND_H
#define RTS_SOUND_H

#include "rts_type.h"

void RtsPlaySound(RtsSound sound, int32_t x, int32_t y, bool own, uint16_t delay = 0);
void RtsSoundTick();
void RtsClearSounds();

#endif /* RTS_SOUND_H */
