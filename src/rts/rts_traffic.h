/*
 * This file is part of OpenTTD.
 * OpenTTD is free software; you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 2.
 * OpenTTD is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details. You should have received a copy of the GNU General Public License along with OpenTTD. If not, see <https://www.gnu.org/licenses/old-licenses/gpl-2.0>.
 */

/** @file rts_traffic.h Military vehicles on roads and railways: they stop cars and slow trains, and fast trains ram them. */

#ifndef RTS_TRAFFIC_H
#define RTS_TRAFFIC_H

#include "../stdafx.h"

struct RoadVehicle;
struct Train;
struct Squad;

/**
 * RoadVehicle::blocked_ctr of a vehicle that waits behind a military vehicle, directly or in the queue. The first one has
 * #RTS_QUEUE_FIRST, every following one a number that is one lower. Such vehicles do not lose their patience and drive
 * through each other after a while. The number of places is limited, so a queue that bites its own tail comes to an end.
 */
static constexpr uint16_t RTS_QUEUE_FIRST = 0xFFFF;
static constexpr uint16_t RTS_QUEUE_LAST = 0xFF00; ///< See #RTS_QUEUE_FIRST.

void RtsCollectRoadblocks();
bool RtsIsRoadVehicleBlocked(const RoadVehicle *front);
bool RtsIsTrainBlocked(const Train *consist);

void RtsCollectTrains();
bool RtsMustWaitForTrain(const Squad *sq);
void RtsTrainsRamVehicles();

#endif /* RTS_TRAFFIC_H */
