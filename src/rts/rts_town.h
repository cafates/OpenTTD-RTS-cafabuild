/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_town.h Towns as the goal of the war: who holds them, how they are captured, and their militia.
 */

#ifndef RTS_TOWN_H
#define RTS_TOWN_H

#include "rts_building.h"
#include "rts_type.h"
#include "../company_type.h"
#include "../economy_type.h"
#include "../town_type.h"

/** What the war knows about a town, on top of OpenTTD's Town. Part of the game state. */
struct RtsTown : RtsProduction {
	TownID town = TownID::Invalid(); ///< The town.
	Owner owner = RTS_MILITIA_OWNER; ///< The company that holds it, or #RTS_MILITIA_OWNER while nobody does.
	CompanyID captor = CompanyID::Invalid(); ///< The company whose capture is in progress.
	uint16_t progress_capture = 0; ///< Progress of the capture, in soldier ticks; the town changes hands at #RTS_CAPTURE_WORK.
	uint8_t militia_wait = 0; ///< Days without enemies since the militia had losses.

	/** @return Does nobody hold the town? */
	inline bool IsNeutral() const { return this->owner == RTS_MILITIA_OWNER; }
	/** @return Does nobody hold or attack the town? */
	inline bool IsFree() const { return this->IsNeutral() && this->progress_capture == 0; }
};

/** The towns, by their ID. Ordered, so it is always iterated in the same order. */
extern std::map<TownID, RtsTown> _rts_towns;

/** Soldier ticks to capture a town: a squad of 6 needs one minute. */
static constexpr uint16_t RTS_CAPTURE_WORK = 6 * 2220;

const RtsTown *RtsGetTown(TownID town);
Owner RtsGetTownOwner(TownID town);
bool RtsHasTown(Owner owner);
uint32_t RtsGetFirstTownLimit();
Money RtsGetTownIncome(const RtsTown &t);
Money RtsGetIncome(Owner owner);
Money RtsGetArmyUpkeep(Owner owner);
Point RtsGetFlagPoint(TownID town);
uint RtsGetBuildRadius(TownID town);
void RtsSetTownOwner(RtsTown &t, Owner owner);

void RtsTownTick();
uint32_t RtsTownChecksum(uint32_t hash);
void RtsTownAfterLoad();
void RtsTownsChangeOwnership(CompanyID old_owner, CompanyID new_owner);

#endif /* RTS_TOWN_H */
