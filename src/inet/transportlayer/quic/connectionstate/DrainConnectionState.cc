//
// Copyright (C) 2025 OpenSim Ltd.
//
// SPDX-License-Identifier: LGPL-3.0-or-later
//

#include "DrainConnectionState.h"
#include "../exception/ConnectionClosedException.h"

namespace inet {
namespace quic {

ConnectionState *DrainConnectionState::processOneRttPacket(const Ptr<const OneRttPacketHeader>& packetHeader, Packet *pkt)
{
    EV_DEBUG << "processOneRttPacket in " << name << endl;
    discardFrames(pkt);
    return this;
}

ConnectionState *DrainConnectionState::processConnectionCloseTimeout(cMessage *msg)
{
    throw ConnectionClosedException("DrainConnectionState: Waited long enough after CONNECTION_CLOSE frame. Destroy connection.");
}

ConnectionState *DrainConnectionState::processLossDetectionTimeout(cMessage *msg)
{
    // The connection is draining; a stale loss-detection timer is harmless here. Ignore it
    // rather than throwing (it is not re-armed in this state).
    EV_DEBUG << "loss detection timeout ignored in " << name << endl;
    return this;
}

} /* namespace quic */
} /* namespace inet */
