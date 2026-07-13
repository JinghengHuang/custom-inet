//
// Copyright (C) 2019-2024 Timo Völker, Ekaterina Volodina
// Copyright (C) 2025 OpenSim Ltd.
//
// SPDX-License-Identifier: LGPL-3.0-or-later
//

#ifndef INET_APPLICATIONS_QUIC_SCHEDULER_PRIORITYSCHEDULER_H_
#define INET_APPLICATIONS_QUIC_SCHEDULER_PRIORITYSCHEDULER_H_

#include "IScheduler.h"

namespace inet {
namespace quic {

/**
 * Strict-priority stream scheduler with round-robin among equal priorities.
 *
 * QUIC itself defines no priority mechanism: RFC 9000 section 2.3 states that "QUIC does not
 * provide a mechanism for exchanging prioritization information", and that instead "a QUIC
 * implementation SHOULD provide ways in which an application can indicate the relative priority
 * of streams". This scheduler is that facility. The application attaches a priority to each
 * stream write (QuicStreamReq::priority); lower numbers are served first, matching the
 * convention of both HTTP/3 Extensible Priorities (RFC 9218) and Media over QUIC Transport,
 * whose send-order algorithm (draft-ietf-moq-transport section 7.2) requires the publisher to
 * schedule the highest-priority schedulable object first.
 *
 * The default RRScheduler serves all streams equally, which makes it impossible for an
 * application to protect a latency-critical stream from a bulk one sharing the connection.
 */
class PriorityScheduler: public IScheduler {
public:
    using IScheduler::IScheduler;
    virtual ~PriorityScheduler() {}

    virtual Stream *selectStream(uint64_t maxFrameSize) override;

private:
    // Round-robin cursor, applied only among streams sharing the best priority, so that equal
    // priority streams still get a fair share instead of the lowest stream id starving the rest.
    uint64_t lastScheduledStreamId = 0;
    bool hasLastScheduled = false;
};

} /* namespace quic */
} /* namespace inet */

#endif /* INET_APPLICATIONS_QUIC_SCHEDULER_PRIORITYSCHEDULER_H_ */
