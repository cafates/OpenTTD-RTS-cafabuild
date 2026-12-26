/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/**
 * @file rts_artillery.cpp Indirect fire, and the behaviour of the guns on the map.
 *
 * A gun drives like the other vehicles (see rts_vehicle.cpp), but shoots only when it stands and is deployed:
 * the crew of the towed gun digs it in, which takes a while; the self-propelled one only raises its barrel.
 * It packs up again before it drives.
 *
 * It fires at what its own side sees. The shells fly over everything and land around the target: the farther, the
 * less exact. What they do where they land is in RtsShellLands() in rts_combat.cpp, next to the other explosions.
 *
 * Without orders the guns choose enemies themselves, but spare towns and the buildings of their own side.
 * With orders they shoot at anything, only never next to their own people.
 *
 * Everything here runs in the game loop on every client: integer maths and the synchronised Random() only.
 */

#include "../stdafx.h"
#include "../company_func.h"
#include "../core/random_func.hpp"
#include "../map_func.h"
#include "../tile_map.h"
#include "../timer/timer_game_tick.h"
#include "rts_artillery.h"
#include "rts_building.h"
#include "rts_civilian.h"
#include "rts_combat.h"
#include "rts_cover.h"
#include "rts_effects.h"
#include "rts_gui.h"
#include "rts_sound.h"
#include "rts_unit.h"
#include "rts_vehicle.h"

#include "../safeguards.h"

/** How far a shell flies in a tick, in RTS units: about 9 tiles per second. */
static constexpr int RTS_SHELL_SPEED = 64;
/** Shortest flight of a shell, in ticks. */
static constexpr uint16_t RTS_SHELL_MIN_FLIGHT = 40;
/** Even at a short distance the shells miss by up to this much, in RTS units. */
static constexpr int32_t RTS_SHELL_MIN_SPREAD = 96;
/** A shell can be heard coming this many ticks before it lands. */
static constexpr uint16_t RTS_SHELL_WHISTLE_TICKS = 33;
/** Guns look around and check their target this often, in ticks. */
static constexpr uint RTS_ARTILLERY_THINK_INTERVAL = 16;
/** Without an order the guns do not shoot at anything this close to houses, civilians, or military buildings of their side, in tiles. */
static constexpr int RTS_SPARE_TILES = 2;
/** Tanks are hard to hurt with shells from above: they count as this many times farther away (squared). */
static constexpr int RTS_TANK_RELUCTANCE = 4;
/** Targets that move are hard to hit: they count as this many times farther away (squared). */
static constexpr int RTS_MOVING_RELUCTANCE = 4;

std::vector<RtsShell> _rts_shells;

/* ---------------------------------------------------------------------------------------------- */
/* What the own side sees                                                                           */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Where to aim at a squad: the middle of its soldiers, who may stand away from the centre of the formation.
 * @param sq The squad.
 * @return The point in RTS units.
 */
Point RtsGetSquadMiddle(const Squad *sq)
{
	int64_t x = 0;
	int64_t y = 0;
	int64_t n = 0;
	for (SoldierID id : sq->soldiers) {
		const Soldier *s = Soldier::Get(id);
		if (!s->IsAlive()) continue;
		x += s->x;
		y += s->y;
		n++;
	}
	if (n == 0) return { sq->x, sq->y };
	return { static_cast<int32_t>(x / n), static_cast<int32_t>(y / n) };
}

/**
 * Can a squad or vehicle look around? Not from inside something that moves.
 * @param sq The squad.
 * @param owner The side it should belong to.
 * @return \c true if it can.
 */
static bool RtsCanSpot(const Squad *sq, Owner owner)
{
	return sq->owner == owner && !sq->IsInside() && !sq->soldiers.empty();
}

/**
 * Does a unit of a side see a point? Houses and other buildings hide what is behind them.
 * @param owner The side.
 * @param x X of the point in RTS units.
 * @param y Y of the point in RTS units.
 * @return \c true if it is seen.
 */
bool RtsIsPointSeen(Owner owner, int32_t x, int32_t y)
{
	constexpr int64_t range2 = static_cast<int64_t>(RTS_SPOTTING_RANGE) * RTS_SPOTTING_RANGE;
	for (const Squad *sq : Squad::Iterate()) {
		if (!RtsCanSpot(sq, owner) || RtsDistanceSquared(sq->x, sq->y, x, y) > range2) continue;
		if (RtsHasLineOfFire(sq->x, sq->y, x, y)) return true;
		/* The first soldier may look around a corner. */
		const Soldier *s = Soldier::Get(sq->soldiers.front());
		if (!sq->IsVehicle() && RtsHasLineOfFire(s->x, s->y, x, y)) return true;
	}
	return false;
}

/**
 * Does a unit of a side see an enemy squad or vehicle, or fight it?
 * @param owner The side.
 * @param target The enemy.
 * @return \c true if it is seen.
 */
bool RtsIsSquadSeen(Owner owner, const Squad *target)
{
	if (target->soldiers.empty()) return false;
	for (const Squad *sq : Squad::Iterate()) {
		/* The guns themselves "fight" what others see, that does not count. */
		if (RtsCanSpot(sq, owner) && sq->enemy == target->index && !RtsGetWeaponInfo(sq->weapon).IsArtillery()) return true;
	}
	const Point middle = RtsGetSquadMiddle(target);
	if (RtsIsPointSeen(owner, middle.x, middle.y)) return true;
	const Soldier *s = Soldier::Get(target->soldiers.front());
	return !target->IsVehicle() && RtsIsPointSeen(owner, s->x, s->y);
}

/* ---------------------------------------------------------------------------------------------- */
/* What a gun may shoot at                                                                          */
/* ---------------------------------------------------------------------------------------------- */

/**
 * How far a shell may land from where it was aimed at, along each axis.
 * @param dist The distance in RTS units.
 * @param wi The weapon.
 * @return The largest error in RTS units.
 */
static int32_t RtsShellSpread(int64_t dist, const RtsWeaponInfo &wi)
{
	return std::max<int32_t>(RTS_SHELL_MIN_SPREAD, static_cast<int32_t>(dist * wi.spread / 1024));
}

/**
 * Is a point neither too far away for a gun nor too close?
 * @param gun_x X of the gun in RTS units.
 * @param gun_y Y of the gun in RTS units.
 * @param x X of the point in RTS units.
 * @param y Y of the point in RTS units.
 * @param wi The weapon.
 * @return \c true if it can be reached.
 */
bool RtsIsInArtilleryRange(int32_t gun_x, int32_t gun_y, int32_t x, int32_t y, const RtsWeaponInfo &wi)
{
	const int64_t d2 = RtsDistanceSquared(gun_x, gun_y, x, y);
	return d2 <= static_cast<int64_t>(wi.range) * wi.range && d2 >= static_cast<int64_t>(wi.min_range) * wi.min_range;
}

/**
 * Could a shell aimed at a point hurt the own side? Its tanks do not mind explosions near them, only direct hits.
 * @param owner The side.
 * @param x X of the point in RTS units.
 * @param y Y of the point in RTS units.
 * @param radius How far from the point it is dangerous, in RTS units.
 * @return \c true if somebody is too close.
 */
static bool RtsIsOwnSideNear(Owner owner, int32_t x, int32_t y, int32_t radius)
{
	const int64_t radius2 = static_cast<int64_t>(radius) * radius;
	/* Nobody is this far away from the middle of his squad, except when he runs after it. */
	const int64_t reach = radius + 6 * RTS_TILE_UNITS;
	for (const Squad *sq : Squad::Iterate()) {
		if (sq->owner != owner || sq->IsInside() || RtsDistanceSquared(sq->x, sq->y, x, y) > reach * reach) continue;
		for (SoldierID id : sq->soldiers) {
			const Soldier *s = Soldier::Get(id);
			if (s->IsAlive() && RtsDistanceSquared(s->x, s->y, x, y) < radius2) return true;
		}
	}
	return false;
}

/**
 * Is there something near a point that the guns spare when they choose their targets themselves:
 * houses, civilians, or military buildings of their own side?
 * @param owner The side.
 * @param x X of the point in RTS units.
 * @param y Y of the point in RTS units.
 * @return \c true if so.
 */
static bool RtsIsSpared(Owner owner, int32_t x, int32_t y)
{
	const TileIndex centre = RtsTileAt(x, y);
	for (int dy = -RTS_SPARE_TILES; dy <= RTS_SPARE_TILES; dy++) {
		for (int dx = -RTS_SPARE_TILES; dx <= RTS_SPARE_TILES; dx++) {
			const TileIndex tile = TileAddWrap(centre, dx, dy);
			if (tile == INVALID_TILE) continue;
			if (IsTileType(tile, TileType::House)) return true;
			const RtsBuilding *b = RtsGetBuildingAt(tile);
			if (b != nullptr && b->GetOwner() == owner) return true;
		}
	}
	constexpr int64_t radius = RTS_SPARE_TILES * RTS_TILE_UNITS;
	for (const Civilian *c : Civilian::Iterate()) {
		if (c->IsVisible() && RtsDistanceSquared(c->x, c->y, x, y) < radius * radius) return true;
	}
	return false;
}

/**
 * Can a gun shoot at a point now: in range, seen by its own side, and nobody of its own side next to it?
 * @param owner The side.
 * @param gun_x X of the gun in RTS units.
 * @param gun_y Y of the gun in RTS units.
 * @param x X of the point in RTS units.
 * @param y Y of the point in RTS units.
 * @param wi The weapon.
 * @return \c true if it can.
 */
bool RtsCanShellPoint(Owner owner, int32_t gun_x, int32_t gun_y, int32_t x, int32_t y, const RtsWeaponInfo &wi)
{
	if (!RtsIsInArtilleryRange(gun_x, gun_y, x, y, wi)) return false;
	const int64_t dist = RtsIntSqrt(static_cast<uint64_t>(RtsDistanceSquared(gun_x, gun_y, x, y)));
	if (RtsIsOwnSideNear(owner, x, y, wi.splash_radius + RtsShellSpread(dist, wi))) return false;
	return RtsIsPointSeen(owner, x, y);
}

/**
 * Can a gun shoot at an enemy squad or vehicle now?
 * @param owner The side of the gun.
 * @param gun_x X of the gun in RTS units.
 * @param gun_y Y of the gun in RTS units.
 * @param target The enemy.
 * @param wi The weapon.
 * @param ordered Did the player order it? Else towns and own buildings are spared.
 * @return \c true if it can.
 */
bool RtsCanShellSquad(Owner owner, int32_t gun_x, int32_t gun_y, const Squad *target, const RtsWeaponInfo &wi, bool ordered)
{
	if (!RtsAreEnemies(owner, target->owner) || target->IsInside()) return false;
	const Point middle = RtsGetSquadMiddle(target);
	if (!RtsIsInArtilleryRange(gun_x, gun_y, middle.x, middle.y, wi)) return false;
	const int64_t dist = RtsIntSqrt(static_cast<uint64_t>(RtsDistanceSquared(gun_x, gun_y, middle.x, middle.y)));
	if (RtsIsOwnSideNear(owner, middle.x, middle.y, wi.splash_radius + RtsShellSpread(dist, wi))) return false;
	if (!ordered && RtsIsSpared(owner, middle.x, middle.y)) return false;
	return RtsIsSquadSeen(owner, target);
}

/**
 * Choose an enemy for a gun without orders: near, standing, and no tank if possible.
 * @param owner The side of the gun.
 * @param gun_x X of the gun in RTS units.
 * @param gun_y Y of the gun in RTS units.
 * @param wi The weapon.
 * @param current The enemy it shoots at now, which it only leaves for a much better one, or SquadID::Invalid().
 * @return The enemy, or \c nullptr.
 */
Squad *RtsFindArtilleryTarget(Owner owner, int32_t gun_x, int32_t gun_y, const RtsWeaponInfo &wi, SquadID current)
{
	static std::vector<std::pair<int64_t, Squad *>> candidates;
	candidates.clear();
	for (Squad *sq : Squad::Iterate()) {
		if (!RtsAreEnemies(owner, sq->owner) || sq->IsInside() || !RtsIsInArtilleryRange(gun_x, gun_y, sq->x, sq->y, wi)) continue;
		int64_t score = RtsDistanceSquared(gun_x, gun_y, sq->x, sq->y);
		if (sq->type == RtsUnitType::Tank) score *= RTS_TANK_RELUCTANCE;
		if (sq->state == SquadState::Moving) score *= RTS_MOVING_RELUCTANCE;
		if (sq->index == current) score /= 4;
		candidates.emplace_back(score, sq);
	}
	/* Whether they are seen takes longer to find out, so the best ones first. */
	std::ranges::sort(candidates, [](const auto &a, const auto &b) { return a.first != b.first ? a.first < b.first : a.second->index < b.second->index; });
	for (const auto &[score, sq] : candidates) {
		if (RtsCanShellSquad(owner, gun_x, gun_y, sq, wi, false)) return sq;
	}
	return nullptr;
}

/* ---------------------------------------------------------------------------------------------- */
/* Shells                                                                                           */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Is a shell part of a fight of the player of this computer? Only for the sounds.
 * @param shell The shell.
 * @return \c true if it is his shell, or lands near his units.
 */
static bool RtsIsOwnFight(const RtsShell &shell)
{
	return shell.owner == _local_company || RtsIsOwnSideNear(_local_company, shell.x, shell.y, 4 * RTS_TILE_UNITS);
}

/**
 * Fire a shell. It lands near the target after a while.
 * @param owner The side of the gun.
 * @param gun_x X of the gun in RTS units.
 * @param gun_y Y of the gun in RTS units.
 * @param x X of the target in RTS units.
 * @param y Y of the target in RTS units.
 * @param weapon The weapon.
 * @param order What the player ordered to shoot at, see RtsShell::order.
 */
void RtsFireShell(Owner owner, int32_t gun_x, int32_t gun_y, int32_t x, int32_t y, RtsWeapon weapon, TileIndex order)
{
	const RtsWeaponInfo &wi = RtsGetWeaponInfo(weapon);
	const int64_t dist = RtsIntSqrt(static_cast<uint64_t>(RtsDistanceSquared(gun_x, gun_y, x, y)));
	const int32_t spread = RtsShellSpread(dist, wi);

	/* The error along each axis is the average of two random numbers, so small errors are more common than large ones.
	 * One Random() per statement: compilers may change the order within an expression. */
	auto error = [spread]() {
		const int32_t a = static_cast<int32_t>(RandomRange(2 * spread + 1)) - spread;
		const int32_t b = static_cast<int32_t>(RandomRange(2 * spread + 1)) - spread;
		return (a + b) / 2;
	};
	const int32_t error_x = error();
	const int32_t error_y = error();

	RtsShell shell;
	shell.from_x = gun_x;
	shell.from_y = gun_y;
	shell.x = Clamp<int32_t>(x + error_x, 0, Map::SizeX() * RTS_TILE_UNITS - 1);
	shell.y = Clamp<int32_t>(y + error_y, 0, Map::SizeY() * RTS_TILE_UNITS - 1);
	shell.flight = std::max<uint16_t>(RTS_SHELL_MIN_FLIGHT, static_cast<uint16_t>(dist / RTS_SHELL_SPEED));
	shell.left = shell.flight;
	shell.weapon = weapon;
	shell.owner = owner;
	shell.order = order;
	_rts_shells.push_back(shell);

	RtsPlaySound(wi.sound, gun_x, gun_y, RtsIsOwnFight(shell));
	RtsCiviliansHearShot(gun_x, gun_y, gun_x, gun_y);
}

/** Let the shells fly on, and explode where they land. Called once per tick, after the squads moved. */
void RtsShellTick()
{
	if (_rts_shells.empty()) return;
	for (RtsShell &shell : _rts_shells) {
		RtsMarkShellDirty(shell);
		if (shell.left > 0) shell.left--;
		if (shell.left == RTS_SHELL_WHISTLE_TICKS) RtsPlaySound(RtsSound::Incoming, shell.x, shell.y, RtsIsOwnFight(shell));
		if (shell.left == 0) {
			RtsShellLands(shell, RtsIsOwnFight(shell));
		} else {
			RtsMarkShellDirty(shell);
		}
	}
	std::erase_if(_rts_shells, [](const RtsShell &shell) { return shell.left == 0; });
}

/**
 * A company is removed or bought: its shells in the air belong to somebody else.
 * @param old_owner The company that goes away.
 * @param new_owner The company that takes over, or INVALID_OWNER.
 */
void RtsShellsChangeOwnership(Owner old_owner, Owner new_owner)
{
	for (RtsShell &shell : _rts_shells) {
		if (shell.owner == old_owner) shell.owner = new_owner == INVALID_OWNER ? RTS_HOSTILE_OWNER : new_owner;
	}
}

/** Remove shells that make no sense (damaged savegame). */
void RtsShellsAfterLoad()
{
	std::erase_if(_rts_shells, [](const RtsShell &shell) {
		return shell.x < 0 || shell.y < 0 || shell.x >= static_cast<int32_t>(Map::SizeX()) * RTS_TILE_UNITS || shell.y >= static_cast<int32_t>(Map::SizeY()) * RTS_TILE_UNITS ||
				shell.left == 0 || shell.left > shell.flight || !RtsGetWeaponInfo(shell.weapon).IsArtillery();
	});
}

/**
 * Mix the shells into the network checksum.
 * @param hash The checksum so far (FNV-1a).
 * @return The new checksum.
 */
uint32_t RtsShellChecksum(uint32_t hash)
{
	for (const RtsShell &shell : _rts_shells) {
		for (uint32_t v : { static_cast<uint32_t>(shell.from_x), static_cast<uint32_t>(shell.from_y), static_cast<uint32_t>(shell.x), static_cast<uint32_t>(shell.y),
				static_cast<uint32_t>(shell.left), static_cast<uint32_t>(shell.flight), static_cast<uint32_t>(shell.weapon), static_cast<uint32_t>(shell.owner.base()), shell.order.base() }) {
			for (int i = 0; i < 4; i++) {
				hash ^= (v >> (i * 8)) & 0xFF;
				hash *= 16777619U;
			}
		}
	}
	return hash;
}

/* ---------------------------------------------------------------------------------------------- */
/* The guns                                                                                         */
/* ---------------------------------------------------------------------------------------------- */

/**
 * Drive towards something until it is well in range, then stand.
 * @param sq The gun.
 * @param x X of the target in RTS units.
 * @param y Y of the target in RTS units.
 * @param wi Its weapon.
 */
static void RtsApproachTarget(Squad *sq, int32_t x, int32_t y, const RtsWeaponInfo &wi)
{
	const int64_t d2 = RtsDistanceSquared(sq->x, sq->y, x, y);
	if (sq->state == SquadState::Idle) {
		if (d2 > static_cast<int64_t>(wi.range) * wi.range) sq->GoTo(RtsTileAt(x, y));
		return;
	}
	/* A bit closer than necessary, so it does not have to pack up again when the target takes a step back. */
	const int64_t stop = static_cast<int64_t>(wi.range) * 7 / 8;
	if (d2 <= stop * stop) {
		sq->Stop();
	} else if (sq->state == SquadState::Moving && DistanceMax(RtsTileAt(x, y), sq->dest) > 1) {
		sq->GoTo(RtsTileAt(x, y));
	}
}

/** Carry out the orders of a gun, and choose what it shoots at: Squad::enemy, or Squad::fire_tile without an enemy. */
void Squad::ArtilleryThink()
{
	const RtsWeaponInfo &wi = RtsGetWeaponInfo(this->weapon);
	if (this->enemy != SquadID::Invalid() && !Squad::IsValidID(this->enemy)) this->enemy = SquadID::Invalid();
	if ((TimerGameTick::counter + this->index.base()) % RTS_ARTILLERY_THINK_INTERVAL != 0) return;

	/* The ordered target. */
	const Squad *t = Squad::GetIfValid(this->target);
	if (t != nullptr && t->IsAboard()) t = Squad::GetIfValid(t->carrier); // It got into a carrier: shoot at the carrier.
	if (t != nullptr && (!RtsAreEnemies(this->owner, t->owner) || t->IsRiding())) t = nullptr;
	if (this->target != (t == nullptr ? SquadID::Invalid() : t->index)) {
		RtsOnSquadOrderChanged(this);
		this->target = t == nullptr ? SquadID::Invalid() : t->index;
		RtsOnSquadOrderChanged(this);
	}

	int32_t x, y;
	bool at_order = false;
	if (t != nullptr) {
		RtsApproachTarget(this, t->x, t->y, wi);
		if (this->state == SquadState::Idle && RtsCanShellSquad(this->owner, this->x, this->y, t, wi, true)) {
			this->enemy = t->index;
			return;
		}
	} else if (this->fire_tile != INVALID_TILE) {
		if (!RtsGetFireOrderPoint(this, this->x, this->y, x, y)) {
			/* Destroyed or captured. */
			RtsOnSquadOrderChanged(this);
			this->fire_tile = INVALID_TILE;
			RtsOnSquadOrderChanged(this);
		} else {
			RtsApproachTarget(this, x, y, wi);
			at_order = this->state == SquadState::Idle && RtsCanShellPoint(this->owner, this->x, this->y, x, y, wi);
		}
	}

	/* On its own, also while nobody sees the ordered target. */
	const Squad *e = nullptr;
	if (this->state == SquadState::Idle && !at_order) e = RtsFindArtilleryTarget(this->owner, this->x, this->y, wi, this->enemy);
	this->enemy = e == nullptr ? SquadID::Invalid() : e->index;
}

/**
 * Where a gun aims now.
 * @param[out] x X in RTS units.
 * @param[out] y Y in RTS units.
 * @return \c false if there is nothing in range to shoot at.
 */
bool Squad::GetArtilleryAim(int32_t &x, int32_t &y) const
{
	const RtsWeaponInfo &wi = RtsGetWeaponInfo(this->weapon);
	if (const Squad *e = Squad::GetIfValid(this->enemy); e != nullptr) {
		const Point middle = RtsGetSquadMiddle(e);
		x = middle.x;
		y = middle.y;
	} else if (this->fire_tile == INVALID_TILE || !RtsGetFireOrderPoint(this, this->x, this->y, x, y)) {
		return false;
	}
	return RtsIsInArtilleryRange(this->x, this->y, x, y, wi);
}

/**
 * Run the shooting of a gun for one tick. Its hull already points at the target if there is one.
 * @param sq The gun.
 * @param v Its only member.
 * @param aimed Does it point at the target?
 */
void RtsArtilleryCombatTick(Squad *sq, Soldier *v, bool aimed)
{
	if (v->fire_anim > 0) v->fire_anim--;
	if (v->cooldown > 0) v->cooldown--;
	if (!aimed || v->cooldown > 0 || sq->state != SquadState::Idle || v->deploy < RtsGetVehicleInfo(sq->type).deploy_ticks) return;

	int32_t x, y;
	if (!sq->GetArtilleryAim(x, y)) return;
	/* Things may have changed since the gun looked last. */
	const RtsWeaponInfo &wi = RtsGetWeaponInfo(sq->weapon);
	const Squad *e = Squad::GetIfValid(sq->enemy);
	const bool can = e != nullptr ? RtsCanShellSquad(sq->owner, sq->x, sq->y, e, wi, sq->target == e->index) : RtsCanShellPoint(sq->owner, sq->x, sq->y, x, y, wi);
	if (!can) {
		v->cooldown = RTS_ARTILLERY_THINK_INTERVAL;
		return;
	}

	RtsFireShell(sq->owner, v->x, v->y, x, y, sq->weapon, e == nullptr ? sq->fire_tile : INVALID_TILE);
	v->cooldown = static_cast<uint16_t>(wi.reload + RandomRange(wi.reload_random + 1));
	v->fire_anim = 6;
	const Point muzzle = RtsMuzzle(v);
	RtsAddImpact(RtsEffectType::GunFlash, muzzle.x, muzzle.y, 0);
	v->MarkDirty();
}
