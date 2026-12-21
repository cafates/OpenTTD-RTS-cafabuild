/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_sl.cpp Saving and loading of the RTS units.
 *
 * The fork does not touch the upstream savegame version (SaveLoadVersion). Instead:
 *  - all RTS chunks are "table" chunks: they store the names of their fields, so fields
 *    can be added later and old savegames still load (missing fields keep their defaults);
 *  - the RTSV chunk stores the RTS savegame version, for conversions that need more than that.
 * Savegames without RTS chunks (vanilla OpenTTD, or before M1) load with no units.
 *
 * The same code sends the game to clients joining a network game, so everything that
 * the simulation uses must be saved here.
 */

#include "../stdafx.h"
#include "../saveload/saveload.h"
#include "../saveload/saveload_error.hpp"
#include "rts_unit.h"

#include "../safeguards.h"

/**
 * Version of the RTS savegame data.
 *  - 0: no RTS data (savegame from before M1 or from vanilla OpenTTD).
 *  - 1: M1, squads and soldiers.
 *  - 2: squads walk in straight pieces: Squad::seg_x, Squad::seg_y, Squad::seg_done.
 */
static constexpr uint16_t RTS_SAVEGAME_VERSION = 2;

/** RTS savegame version of the game being loaded; 0 when it has no RTS data. Reset after loading. */
uint16_t _rts_savegame_version = 0;

/** Description of the RTSV chunk. */
static const SaveLoad _rts_version_desc[] = {
	SaveLoad::Variable<VarFileType::U16>("version", SLE_GLOBAL_ADDRESS(_rts_savegame_version)),
};

/** Description of a squad within the savegame. */
static const SaveLoad _squad_desc[] = {
	SaveLoad::Variable<VarFileType::U8>("owner", SLE_OBJECT_ADDRESS(Squad, owner)),
	SaveLoad::Variable<VarFileType::U8>("state", SLE_OBJECT_ADDRESS(Squad, state)),
	SaveLoad::Variable<VarFileType::U8>("facing", SLE_OBJECT_ADDRESS(Squad, facing)),
	SaveLoad::Variable<VarFileType::I32>("x", SLE_OBJECT_ADDRESS(Squad, x)),
	SaveLoad::Variable<VarFileType::I32>("y", SLE_OBJECT_ADDRESS(Squad, y)),
	SaveLoad::Variable<VarFileType::U32>("dest", SLE_OBJECT_ADDRESS(Squad, dest)),
	SaveLoad::Vector<VarFileType::U32>("path", SLE_OBJECT_ADDRESS(Squad, path)),
	SaveLoad::Variable<VarFileType::U16>("path_pos", SLE_OBJECT_ADDRESS(Squad, path_pos)),
	SaveLoad::Vector<VarFileType::U32>("soldiers", SLE_OBJECT_ADDRESS(Squad, soldiers)),
	SaveLoad::Variable<VarFileType::I32>("seg_x", SLE_OBJECT_ADDRESS(Squad, seg_x)),
	SaveLoad::Variable<VarFileType::I32>("seg_y", SLE_OBJECT_ADDRESS(Squad, seg_y)),
	SaveLoad::Variable<VarFileType::I32>("seg_done", SLE_OBJECT_ADDRESS(Squad, seg_done)),
};

/** Description of a soldier within the savegame. */
static const SaveLoad _soldier_desc[] = {
	SaveLoad::Variable<VarFileType::U16>("squad", SLE_OBJECT_ADDRESS(Soldier, squad)),
	SaveLoad::Variable<VarFileType::U8>("slot", SLE_OBJECT_ADDRESS(Soldier, slot)),
	SaveLoad::Variable<VarFileType::U8>("direction", SLE_OBJECT_ADDRESS(Soldier, direction)),
	SaveLoad::Variable<VarFileType::I32>("x", SLE_OBJECT_ADDRESS(Soldier, x)),
	SaveLoad::Variable<VarFileType::I32>("y", SLE_OBJECT_ADDRESS(Soldier, y)),
};

/** RTS savegame version. */
struct RTSVChunkHandler : ChunkHandler {
	RTSVChunkHandler() : ChunkHandler("RTSV", ChunkType::Table) {}

	void Save() const override
	{
		SlTableHeader(_rts_version_desc);
		_rts_savegame_version = RTS_SAVEGAME_VERSION;
		SlSetArrayIndex(0);
		SlGlobList(_rts_version_desc);
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_rts_version_desc);
		if (SlIterateArray() == -1) return;
		SlGlobList(slt);
		if (SlIterateArray() != -1) SlErrorCorrupt("Too many RTSV entries");
	}
};

/** Squads. */
struct RTSQChunkHandler : ChunkHandler {
	RTSQChunkHandler() : ChunkHandler("RTSQ", ChunkType::Table) {}

	void Save() const override
	{
		SlTableHeader(_squad_desc);
		for (Squad *sq : Squad::Iterate()) {
			SlSetArrayIndex(sq->index);
			SlObject(sq, _squad_desc);
		}
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_squad_desc);
		int index;
		while ((index = SlIterateArray()) != -1) {
			Squad *sq = Squad::CreateAtIndex(SquadID(index));
			SlObject(sq, slt);
		}
	}
};

/** Soldiers. */
struct RTSSChunkHandler : ChunkHandler {
	RTSSChunkHandler() : ChunkHandler("RTSS", ChunkType::Table) {}

	void Save() const override
	{
		SlTableHeader(_soldier_desc);
		for (Soldier *s : Soldier::Iterate()) {
			SlSetArrayIndex(s->index);
			SlObject(s, _soldier_desc);
		}
	}

	void Load() const override
	{
		const std::vector<SaveLoad> slt = SlTableHeader(_soldier_desc);
		int index;
		while ((index = SlIterateArray()) != -1) {
			Soldier *s = Soldier::CreateAtIndex(SoldierID(index));
			SlObject(s, slt);
		}
	}
};

static const RTSVChunkHandler RTSV;
static const RTSQChunkHandler RTSQ;
static const RTSSChunkHandler RTSS;
static const ChunkHandlerRef rts_chunk_handlers[] = {
	RTSV,
	RTSQ,
	RTSS,
};

extern const ChunkHandlerTable _rts_chunk_handlers(rts_chunk_handlers);
