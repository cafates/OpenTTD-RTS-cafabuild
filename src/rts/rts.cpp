/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rts.cpp Common entry points of the OpenTTD RTS fork. */

#include "../stdafx.h"
#include "../console_func.h"
#include "../console_internal.h"
#include "../rev.h"
#include "../network/core/network_game_info.h"
#include "rts.h"

#include "../safeguards.h"

/**
 * Print which OpenTTD RTS build is running, so players can check that they all have the same one.
 * @copydoc IConsoleCmdProc
 */
static bool ConRtsVersion(std::span<std::string_view> argv)
{
	if (argv.empty()) {
		IConsolePrint(CC_HELP, "Show the OpenTTD RTS build. All players in a network game need the same build. Usage: 'rts_version'.");
		return true;
	}

	IConsolePrint(CC_DEFAULT, "{}, based on OpenTTD {}", RTS_GAME_NAME, RTS_UPSTREAM_BASE);
	IConsolePrint(CC_DEFAULT, "Revision:         {}", _openttd_revision);
	IConsolePrint(CC_DEFAULT, "Network revision: {}", GetNetworkRevisionString());
	return true;
}

/** Register the console commands of the RTS fork. Called once from IConsoleStdLibRegister(). */
void RtsRegisterConsoleCommands()
{
	IConsole::CmdRegister("rts_version", ConRtsVersion);
}
