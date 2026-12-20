/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rts.h Common entry points of the OpenTTD RTS fork. */

#ifndef RTS_RTS_H
#define RTS_RTS_H

/** Name of the fork, as shown to players. */
inline constexpr std::string_view RTS_GAME_NAME = "OpenTTD RTS";

/** Upstream OpenTTD release this fork is based on. Update it when merging a newer upstream release. */
inline constexpr std::string_view RTS_UPSTREAM_BASE = "16.0";

void RtsRegisterConsoleCommands();

#endif /* RTS_RTS_H */
