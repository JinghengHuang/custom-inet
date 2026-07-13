//
// Copyright (C) 2019-2024 Timo Völker, Ekaterina Volodina
// Copyright (C) 2025 OpenSim Ltd.
//
// SPDX-License-Identifier: LGPL-3.0-or-later
//

#include "QuicResetStreamFrame.h"
#include "../Connection.h"

namespace inet {
namespace quic {

QuicResetStreamFrame::QuicResetStreamFrame(Connection *connection, uint64_t streamId,
                                           uint64_t applicationErrorCode, uint64_t finalSize)
{
    this->connection = connection;
    this->streamId = streamId;
    this->applicationErrorCode = applicationErrorCode;
    this->finalSize = finalSize;

    auto header = createHeader();
    this->setHeader(header);
}

QuicResetStreamFrame::~QuicResetStreamFrame() {
}

void QuicResetStreamFrame::setHeader(Ptr<const FrameHeader> header)
{
    QuicFrame::setHeader(header);
    resetStreamHeader = dynamicPtrCast<const ResetStreamFrameHeader>(header);
}

void QuicResetStreamFrame::onFrameLost()
{
    // RFC 9000 section 13.3: a lost RESET_STREAM must be retransmitted, or the peer would keep
    // waiting for stream data that the sender has already abandoned.
    connection->onResetStreamFrameLost(streamId, applicationErrorCode, finalSize);
}

Ptr<ResetStreamFrameHeader> QuicResetStreamFrame::createHeader()
{
    Ptr<ResetStreamFrameHeader> header = makeShared<ResetStreamFrameHeader>();
    header->setStreamId(streamId);
    header->setApplicationErrorCode(applicationErrorCode);
    header->setFinalSize(finalSize);
    header->calcChunkLength();
    return header;
}

} /* namespace quic */
} /* namespace inet */
