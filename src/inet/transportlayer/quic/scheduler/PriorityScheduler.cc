//
// Copyright (C) 2019-2024 Timo Völker, Ekaterina Volodina
// Copyright (C) 2025 OpenSim Ltd.
//
// SPDX-License-Identifier: LGPL-3.0-or-later
//

#include "PriorityScheduler.h"

namespace inet {
namespace quic {

Stream *PriorityScheduler::selectStream(uint64_t maxFrameSize)
{
    if (streamMap->empty())
        return nullptr;

    // A stream is schedulable only if it can actually put a frame in this packet. This mirrors
    // draft-ietf-moq-transport section 7.1: "An Object is not schedulable if it is known that no
    // part of it can be written due to underlying transport flow control limits."
    int bestPriority = 0;
    bool foundAny = false;
    for (auto& entry : *streamMap) {
        Stream *stream = entry.second;
        if (stream->getNextStreamFrameSize(maxFrameSize) == 0)
            continue;
        if (!foundAny || stream->priority < bestPriority) {
            bestPriority = stream->priority;
            foundAny = true;
        }
    }

    if (!foundAny)
        return nullptr;

    // Among the streams sharing the best priority, continue the round-robin from wherever we
    // left off, so equal-priority streams share the connection rather than the lowest stream id
    // starving its peers. Pick the first schedulable stream with id strictly greater than the
    // last one we served, wrapping around if there is none.
    Stream *firstEligible = nullptr;
    Stream *nextAfterCursor = nullptr;
    for (auto& entry : *streamMap) {
        Stream *stream = entry.second;
        if (stream->priority != bestPriority)
            continue;
        if (stream->getNextStreamFrameSize(maxFrameSize) == 0)
            continue;
        if (firstEligible == nullptr)
            firstEligible = stream;
        if (hasLastScheduled && stream->id > lastScheduledStreamId && nextAfterCursor == nullptr)
            nextAfterCursor = stream;
    }

    Stream *selected = (nextAfterCursor != nullptr) ? nextAfterCursor : firstEligible;
    if (selected != nullptr) {
        lastScheduledStreamId = selected->id;
        hasLastScheduled = true;
        EV_TRACE << "Selected Stream " << selected->id << " (priority " << selected->priority
                 << ") for sending" << endl;
    }
    return selected;
}

} /* namespace quic */
} /* namespace inet */
