//
// Copyright (C) 2019-2024 Timo Völker, Ekaterina Volodina
// Copyright (C) 2025 OpenSim Ltd.
//
// SPDX-License-Identifier: LGPL-3.0-or-later
//

#ifndef INET_TRANSPORTLAYER_QUIC_PACKET_QUICRESETSTREAMFRAME_H_
#define INET_TRANSPORTLAYER_QUIC_PACKET_QUICRESETSTREAMFRAME_H_

#include "QuicFrame.h"

namespace inet {
namespace quic {

class Connection;

/**
 * RESET_STREAM frame (RFC 9000 section 19.4).
 *
 * If the frame is lost it must be retransmitted (RFC 9000 section 13.3), otherwise the peer
 * never learns the stream was abandoned and would wait for data that will never arrive. The
 * frame is re-queued on the connection's control queue in that case.
 */
class QuicResetStreamFrame: public QuicFrame {
public:
    QuicResetStreamFrame(Connection *connection, uint64_t streamId, uint64_t applicationErrorCode,
                         uint64_t finalSize);
    virtual ~QuicResetStreamFrame();

    virtual void setHeader(Ptr<const FrameHeader> header) override;
    virtual void onFrameLost() override;

    uint64_t getStreamId() const { return streamId; }
    uint64_t getFinalSize() const { return finalSize; }

private:
    Connection *connection = nullptr;
    uint64_t streamId = 0;
    uint64_t applicationErrorCode = 0;
    uint64_t finalSize = 0;

    Ptr<const ResetStreamFrameHeader> resetStreamHeader;
    Ptr<ResetStreamFrameHeader> createHeader();
};

} /* namespace quic */
} /* namespace inet */

#endif /* INET_TRANSPORTLAYER_QUIC_PACKET_QUICRESETSTREAMFRAME_H_ */
