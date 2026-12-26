/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_sound.cpp Sounds of the fighting: shots, hits, explosions, collapsing houses.
 *
 * The sounds are in baseset/rts_sounds.cat, which media/baseset/rts/sounds.py makes. They do not
 * depend on the sound set the player chose, and do not take part in the numbering of the sounds of
 * the base set and of NewGRFs.
 *
 * The game loop reports every shot and hit. Hundreds of them per second would only be a loud mush, so
 *  - sounds of one kind start with a small gap between them, the ones in between are dropped;
 *  - unimportant sounds (hits of bullets) are dropped first when many are playing already;
 *  - single shots and hits get quieter the more is playing.
 * A fight outside the screen is only heard when the player takes part in it: dull, quiet, and from its side.
 */

#include "../stdafx.h"
#include "../core/bitmath_func.hpp"
#include "../core/random_func.hpp"
#include "../debug.h"
#include "../fileio_func.h"
#include "../mixer.h"
#include "../random_access_file_type.h"
#include "../settings_type.h"
#include "../soundloader_func.h"
#include "../sound_type.h"
#include "../viewport_func.h"
#include "../window_func.h"
#include "../window_gui.h"
#include "../zoom_func.h"
#include "../network/network.h"
#include "rts_gui.h"
#include "rts_sound.h"
#include "rts_unit.h"

#include "../safeguards.h"

/** File with the sounds. */
static constexpr std::string_view RTS_SOUND_FILE = "rts_sounds.cat";

/** How important a sound is: the number of mixer channels that may be busy when it starts. The rest of the game always keeps some of the 32. */
enum RtsSoundPriority : uint8_t {
	RTS_SP_HIT = 12, ///< Bullets hitting something.
	RTS_SP_SHOT = 19, ///< Shots.
	RTS_SP_BLAST = 25, ///< Guns and explosions.
};

/** Properties of a kind of sound. */
struct RtsSoundInfo {
	uint8_t variants; ///< Number of variants in the file, one is chosen at random.
	uint8_t volume; ///< Volume; #SOUND_EFFECT_MAX_VOLUME is the volume of most other sounds of the game, which are recorded louder.
	uint8_t gap; ///< Least time between two sounds of this kind, in milliseconds.
	RtsSoundPriority priority; ///< How important it is.
	RtsSound distant; ///< What is heard of it from outside the screen, or RtsSound::End for nothing.
};

/** The kinds of sounds, in the order of #RtsSound and of the file. */
static constexpr RtsSoundInfo _rts_sounds[] = {
	/* variants volume gap  priority      distant */
	{ 4,        210,   55, RTS_SP_SHOT,  RtsSound::FarShot }, // Rifle
	{ 4,        205,   45, RTS_SP_SHOT,  RtsSound::FarShot }, // Smg
	{ 4,        215,   50, RTS_SP_SHOT,  RtsSound::FarShot }, // MachineGun
	{ 2,        205,   55, RTS_SP_SHOT,  RtsSound::FarShot }, // Pistol
	{ 2,        215,   90, RTS_SP_BLAST, RtsSound::FarShot }, // Rocket
	{ 2,        225,   90, RTS_SP_BLAST, RtsSound::FarBoom }, // TankGun
	{ 4,      130, 80, RTS_SP_HIT,   RtsSound::End },     // HitGround
	{ 4,      150, 80, RTS_SP_HIT,   RtsSound::End },     // HitWall
	{ 5,      150, 90, RTS_SP_HIT,   RtsSound::End },     // HitMetal
	{ 2,      200, 100, RTS_SP_BLAST, RtsSound::End },     // HitArmour
	{ 3,      165, 80, RTS_SP_HIT,   RtsSound::End },     // HitBody
	{ 3,        220,   90, RTS_SP_BLAST, RtsSound::FarBoom }, // Explosion
	{ 2,        230,  120, RTS_SP_BLAST, RtsSound::FarBoom }, // BigExplosion
	{ 2,        215,  150, RTS_SP_BLAST, RtsSound::FarBoom }, // Collapse
	{ 3,      180, 90, RTS_SP_SHOT,  RtsSound::End },     // FarShot
	{ 2,      210, 200, RTS_SP_BLAST, RtsSound::End },     // FarBoom
	{ 2,        230,  110, RTS_SP_BLAST, RtsSound::FarBoom }, // Howitzer
	{ 3,        150,  150, RTS_SP_SHOT,  RtsSound::End },     // Incoming
};
static_assert(std::size(_rts_sounds) == to_underlying(RtsSound::End));

/** Number of sounds in the file: all variants of all kinds. */
static constexpr uint RTS_SOUND_COUNT = []() {
	uint count = 0;
	for (const RtsSoundInfo &info : _rts_sounds) count += info.variants;
	return count;
}();

/** Volume for each zoom level, the same as for the other sounds of the game. */
static constexpr EnumIndexArray<uint8_t, ZoomLevel, ZoomLevel::End> _rts_volume_by_zoom{
	255, 255, 255, 190, 134, 87
};

/** Volume of a fight just outside the screen. */
static constexpr float RTS_FAR_VOLUME_NEAR = 200;
/** Volume of a fight at the other end of the map. */
static constexpr float RTS_FAR_VOLUME_MIN = 90;
/** How far to the side a sound may be, 0 to 0.5: it is never in one ear only. */
static constexpr float RTS_MAX_PAN = 0.4f;
/** At most this many sounds wait for their bullet to arrive. */
static constexpr size_t RTS_MAX_PENDING_SOUNDS = 1000;

/** A sound that will be played when its bullet arrives. */
struct RtsPendingSound {
	RtsSound sound; ///< What sound.
	bool own; ///< Does the player of this computer take part in the fight?
	uint16_t delay; ///< Ticks until it is played.
	int32_t x; ///< X in RTS units.
	int32_t y; ///< Y in RTS units.
};

/** The sounds of this tick and the ones that wait. */
static std::vector<RtsPendingSound> _rts_pending_sounds;

/** When a sound of each kind was started last. */
static std::array<std::chrono::steady_clock::time_point, to_underlying(RtsSound::End)> _rts_last_played;

/**
 * Get a sound from the file. The samples are loaded when they are needed first.
 * @param index Number of the sound in the file.
 * @return The sound, or \c nullptr if it cannot be played.
 */
static SoundEntry *RtsGetSound(uint index)
{
	/* The entries refer to the file, so it stays open. */
	static std::unique_ptr<RandomAccessFile> file;
	static std::array<SoundEntry, RTS_SOUND_COUNT> sounds{};
	static bool opened = false;

	if (!opened) {
		opened = true;
		if (!FioCheckFileExists(RTS_SOUND_FILE, Subdirectory::Baseset)) {
			Debug(Facility::Misc, Severity::Critical, "[rts] '{}' is missing, there are no sounds of the fighting", RTS_SOUND_FILE);
			return nullptr;
		}
		file = std::make_unique<RandomAccessFile>(RTS_SOUND_FILE, Subdirectory::Baseset);
		const size_t start = file->GetPos();
		if (GB(file->ReadDword(), 0, 31) != RTS_SOUND_COUNT * 8) {
			Debug(Facility::Misc, Severity::Critical, "[rts] '{}' belongs to another version of the game, there are no sounds of the fighting", RTS_SOUND_FILE);
			return nullptr;
		}
		file->SeekTo(start, SEEK_SET);
		for (SoundEntry &sound : sounds) {
			sound.file = file.get();
			sound.file_offset = GB(file->ReadDword(), 0, 31) + start;
			sound.file_size = file->ReadDword();
			sound.source = SoundSource::BasesetNewFormat;
		}
	}

	SoundEntry &sound = sounds[index];
	if (sound.file != nullptr) {
		const bool loaded = LoadSound(sound, static_cast<SoundID>(index));
		sound.file = nullptr; // Also when it failed: do not try again.
		if (!loaded) sound.data = nullptr;
	}
	return sound.data == nullptr || sound.data->empty() ? nullptr : &sound;
}

/**
 * Start a sound, unless there is too much to hear already.
 * @param kind What sound.
 * @param volume Volume, up to 255.
 * @param pan From where, 0 (left) to 1 (right).
 */
static void RtsStartSound(RtsSound kind, float volume, float pan)
{
	const RtsSoundInfo &info = _rts_sounds[to_underlying(kind)];
	const auto now = std::chrono::steady_clock::now();
	auto &last = _rts_last_played[to_underlying(kind)];
	if (now - last < std::chrono::milliseconds(info.gap)) return;

	const uint active = MxCountActiveChannels();
	if (active >= info.priority) return;

	uint index = InteractiveRandomRange(info.variants);
	for (uint i = 0; i < to_underlying(kind); i++) index += _rts_sounds[i].variants;
	const SoundEntry *sound = RtsGetSound(index);
	if (sound == nullptr) return;

	MixerChannel *mc = MxAllocateChannel();
	if (mc == nullptr) return;
	last = now;

	/* Slightly higher or lower each time, so a burst does not sound like a machine. */
	MxSetChannelRawSrc(mc, sound->data, sound->rate * (960 + InteractiveRandomRange(81)) / 1000, sound->bits_per_sample == 16);
	if (info.priority != RTS_SP_BLAST) volume /= std::sqrt(1.0f + active / 8.0f);
	MxSetChannelVolume(mc, static_cast<uint>(volume * info.volume), pan);
	MxActivateChannel(mc);
}

/**
 * Play a sound the way it is heard from where the player looks.
 * @param s The sound.
 */
static void RtsPlayNow(const RtsPendingSound &s)
{
	const Point pt = RtsToScreen(s.x, s.y, RtsGroundHeight(s.x, s.y));

	/* From the back, so the main viewport is checked first. */
	for (const Window *w : Window::IterateFromBack()) {
		if (w->viewport == nullptr) continue;
		const Viewport &vp = *w->viewport;
		if (vp.virtual_width <= 0 || vp.virtual_height <= 0) continue;
		if (!IsInsideBS(pt.x, vp.virtual_left, vp.virtual_width) || !IsInsideBS(pt.y, vp.virtual_top, vp.virtual_height)) continue;

		const float side = static_cast<float>(pt.x - vp.virtual_left) / vp.virtual_width - 0.5f;
		RtsStartSound(s.sound, _rts_volume_by_zoom[vp.zoom], 0.5f + side * 2 * RTS_MAX_PAN);
		return;
	}

	/* Outside the screen. */
	const RtsSound distant = _rts_sounds[to_underlying(s.sound)].distant;
	const Window *main = GetMainWindow();
	if (!s.own || distant == RtsSound::End || main == nullptr || main->viewport == nullptr) return;
	const Viewport &vp = *main->viewport;
	if (vp.virtual_width <= 0 || vp.virtual_height <= 0) return;

	/* Distance from the middle of the screen: 0.5 is its edge. */
	const float dx = static_cast<float>(pt.x - vp.virtual_left) / vp.virtual_width - 0.5f;
	const float dy = static_cast<float>(pt.y - vp.virtual_top) / vp.virtual_height - 0.5f;
	const float outside = std::max(std::abs(dx), std::abs(dy)) - 0.5f;
	const float volume = RTS_FAR_VOLUME_MIN + (RTS_FAR_VOLUME_NEAR - RTS_FAR_VOLUME_MIN) / (1.0f + outside);
	RtsStartSound(distant, volume, 0.5f + std::clamp(dx, -0.5f, 0.5f) * 2 * RTS_MAX_PAN);
}

/**
 * Can the player hear anything at all?
 * @return \c true if sounds should be played.
 */
static bool RtsSoundsOn()
{
	return !_network_dedicated && _settings_client.sound.rts_battle && _settings_client.music.effect_vol > 0;
}

/**
 * Something in the fight makes a sound. It is played at the end of the tick, or later.
 * @param sound What sound.
 * @param x X in RTS units.
 * @param y Y in RTS units.
 * @param own Does the player of this computer take part in the fight? Then it is also heard from outside the screen.
 * @param delay Ticks until it is played, for hits: the bullet has to arrive first.
 */
void RtsPlaySound(RtsSound sound, int32_t x, int32_t y, bool own, uint16_t delay)
{
	if (sound >= RtsSound::End || !RtsSoundsOn() || _rts_pending_sounds.size() >= RTS_MAX_PENDING_SOUNDS) return;
	_rts_pending_sounds.push_back({ sound, own, delay, x, y });
}

/** Forget the sounds that wait, e.g. when another game is loaded. */
void RtsClearSounds()
{
	_rts_pending_sounds.clear();
}

/** Play the sounds of this tick. Called from the game loop. */
void RtsSoundTick()
{
	std::erase_if(_rts_pending_sounds, [](RtsPendingSound &s) {
		if (s.delay > 0 && --s.delay > 0) return false;
		if (RtsSoundsOn()) RtsPlayNow(s);
		return true;
	});
}
