//
// Copyright (C) 2019-2024 Timo Völker, Ekaterina Volodina
// Copyright (C) 2025 OpenSim Ltd.
//
// SPDX-License-Identifier: LGPL-3.0-or-later
//

#include "Stream.h"
#include "../packet/QuicStreamFrame.h"

namespace inet {
namespace quic {

#define minvalue(x,y,z) (x < y ? (x < z ? x : z) : (y < z ? y : z))

Stream::Stream(uint64_t id, Connection *connection, Statistics *connStats) {
    this->id = id;
    this->connection = connection;
    this->streamCreatedTime = simTime();

    this->stats = new Statistics(connStats, "_sid=" + std::to_string(id));
    sendBufferUnsentAppDataStat = stats->createStatisticEntry("sendBufferUnsentAppData");
    streamRcvAppDataStat = stats->createStatisticEntry("streamRcvAppData");
    stats->getMod()->emit(streamRcvAppDataStat, (uint64_t)0);

    streamFlowController = new StreamFlowController(id, connection->getRemoteTransportParameters()->initialMaxStreamData, stats);
    streamFlowControlResponder = new StreamFlowControlResponder(this, connection->getLocalTransportParameters()->initialMaxStreamData, connection->getMaxStreamDataFrameThreshold(), connection->getRoundConsumedDataValue(), stats);
    receiveQueue = new StreamRcvQueue(this, stats);
}

Stream::~Stream() {
    delete streamFlowController;
    delete streamFlowControlResponder;
    delete receiveQueue;
    delete stats;
}

void Stream::enqueueDataFromApp(Ptr<const Chunk> data)
{
    sendQueue.addData(data);
    stats->getMod()->emit(sendBufferUnsentAppDataStat, sendQueue.getTotalDataLengthToSend());
}

uint64_t Stream::getSendQueueLength()
{
    return sendQueue.getTotalDataLength();
}

Ptr<StreamFrameHeader> Stream::createHeader(StreamSndQueue::Region region)
{
    Ptr<StreamFrameHeader> header = makeShared<StreamFrameHeader>();
    header->setStreamId(this->id);
    header->setOffset(B(region.offset).get());
    header->setLength(B(region.length).get());
    header->calcChunkLength();
    return header;
}

uint64_t Stream::getNextStreamFrameSize(uint64_t maxFrameSize)
{
    if (sendReset) {
        // The sending part was reset: nothing more is ever sent on this stream, so it is not
        // schedulable. Keeps the scheduler from picking a stream it can no longer serve.
        return 0;
    }

    StreamSndQueue::Region region = sendQueue.getNextSendRegion();
    if (region.offset == b(-1)) {
        // no data to send
        return 0;
    }

    // check flow control windows
    b availRwnd = B(checkAndGetAvailableRwnd());
    if (availRwnd == b(0)) {
        // cannot send data because flow control window is 0
        return 0;
    }
    if (region.length > availRwnd) {
        region.length = availRwnd;
    }

    auto header = createHeader(region);
    b headerLength = header->getChunkLength();
    b maxFrameBytes = B(maxFrameSize);
    if (maxFrameBytes <= headerLength) {
        // not enough space for the header
        return 0;
    }

    b frameBytes = region.length + headerLength;
    if (maxFrameBytes <= frameBytes) {
        return maxFrameSize;
    }
    return B(frameBytes).get();
}

QuicFrame *Stream::generateStreamFrame(uint64_t offset, uint64_t length)
{
    StreamSndQueue::Region region = sendQueue.getSendRegion(B(offset), B(length));
    if (region.offset == b(-1)) {
        // no data to send
        return nullptr;
    }

    // check flow control windows
    b availRwnd = B(checkAndGetAvailableRwnd());
    if (availRwnd == b(0)) {
        // cannot send data because flow control window is 0
        return nullptr;
    }
    if (region.length > availRwnd) {
        region.length = availRwnd;
    }

    auto header = createHeader(region);
    sendQueue.addOutstandingRegion(region);
    QuicStreamFrame *frame = new QuicStreamFrame(this);
    frame->setHeader(header);

    stats->getMod()->emit(sendBufferUnsentAppDataStat, sendQueue.getTotalDataLengthToSend());

    /* TODO: How to count retransmitted data?
    streamFlowController->onStreamFrameSent(B(region.length).get());
    connectionFlowController->onStreamFrameSent(B(region.length).get());
    */
    return frame;
}

QuicFrame *Stream::generateNextStreamFrame(uint64_t maxFrameSize)
{
    StreamSndQueue::Region region = sendQueue.getNextSendRegion();
    if (region.offset == b(-1)) {
        throw cRuntimeError("Attempt to generate stream frame failed because no data are available.");
    }

    // check flow control windows
    b availRwnd = B(checkAndGetAvailableRwnd());
    if (availRwnd == b(0)) {
        // cannot send data because flow control window is 0
        return nullptr;
    }
    if (region.length > availRwnd) {
        region.length = availRwnd;
    }

    b maxFrameBytes = B(maxFrameSize);
    if (region.length > maxFrameBytes) {
        region.length = B(maxFrameSize - StreamFrameHeader::MIN_HEADER_SIZE);
    }

    auto header = createHeader(region);
    b headerLength = header->getChunkLength();
    EV_DEBUG << "region (" << region.offset << ", " << region.length << ") headerLength = " << headerLength << endl;
    if (maxFrameBytes <= headerLength) {
        throw cRuntimeError("Attempt to generate stream frame failed because maxFrameSize is too small for the stream header.");
    }

    if (maxFrameBytes < region.length + headerLength) {
        region.length = maxFrameBytes - headerLength;
        header = createHeader(region);
        EV_DEBUG << "new region (" << region.offset << ", " << region.length << ") headerLength = " << header->getChunkLength() << endl;
    }

    sendQueue.addOutstandingRegion(region);
    QuicStreamFrame *frame = new QuicStreamFrame(this);
    frame->setHeader(header);

    stats->getMod()->emit(sendBufferUnsentAppDataStat, sendQueue.getTotalDataLengthToSend());

    // RFC 9000 4.1: flow control counts the highest OFFSET sent on the stream, not the number of
    // bytes transmitted, so a retransmission consumes no further credit. Charge only the part of
    // this frame that lies beyond what we have already sent; re-sent regions charge nothing.
    uint64_t endOffset = B(region.offset + region.length).get();
    if (endOffset > highestSentOffset) {
        uint64_t newlySent = endOffset - highestSentOffset;
        highestSentOffset = endOffset;
        streamFlowController->onStreamFrameSent(newlySent);
        connection->getConnectionFlowController()->onStreamFrameSent(newlySent);
    }

    return frame;
}

uint64_t Stream::resetSendStream()
{
    // Already reset: report the same final size, a reset is idempotent.
    if (sendReset)
        return highestSentOffset;

    sendReset = true;

    // Drop everything still queued for this stream. Note we do NOT roll back the flow
    // controller: bytes already sent stay accounted for on both sides (that is exactly what
    // finalSize communicates), while bytes never sent were never counted in the first place.
    sendQueue.discardAll();
    stats->getMod()->emit(sendBufferUnsentAppDataStat, sendQueue.getTotalDataLengthToSend());

    return highestSentOffset;
}

void Stream::onResetStreamReceived(uint64_t finalSize)
{
    if (recvReset)
        return;
    recvReset = true;

    // The tail of the stream will never arrive. RFC 9000 section 4.5: the final size is what both
    // endpoints use to account for the flow control credit the stream consumed. Since we discard
    // the data rather than deliver it, that credit has to be released here -- at BOTH levels.
    //
    // Releasing it only at stream level (which is what processFlowControlResponder does) is not
    // enough: the connection-level responder is otherwise advanced solely in getDataForApp(), on
    // bytes the application actually pops. Bytes abandoned by a reset are never popped, so every
    // reset would permanently burn that much of the connection window. It never reopens, the
    // sender's queue stops draining, and the connection deadlocks -- which is exactly what a
    // publisher doing frequent delivery-timeout resets does to itself.
    updateHighestRecievedOffset(finalSize);

    // Release the credit for every byte of this stream the app never consumed: both the tail the
    // peer abandoned and anything that did arrive but is being discarded here.
    if (finalSize > consumedByApp) {
        uint64_t abandoned = finalSize - consumedByApp;
        consumedByApp = finalSize;

        ConnectionFlowControlResponder *connFcr = connection->getConnectionFlowControlResponder();
        connFcr->updateConsumedData(abandoned);
        if (connFcr->isSendMaxDataFrame())
            connection->getControlQueue()->push_back(connFcr->generateMaxDataFrame());

        processFlowControlResponder(abandoned); // stream-level credit
    }

    // Discard partial data buffered for the app: the object it belongs to can never complete.
    if (receiveQueue != nullptr)
        receiveQueue->discardAll();
}

const Ptr<const Chunk> Stream::getDataToSend(uint64_t offset, uint64_t length)
{
    auto data = sendQueue.getData(B(offset), B(length));
    if (data == nullptr) {
        throw cRuntimeError("Unable to fetch data from send buffer");
    }
    return data;
}

void Stream::streamDataLost(uint64_t offset, uint64_t length)
{
    if (sendReset) {
        // RFC 9000 section 3.1: after RESET_STREAM the sender must not retransmit stream data.
        // The data is gone from the send queue anyway; just don't resurrect the flow-control
        // accounting for it.
        return;
    }

    // Do NOT roll back the flow controllers here. Credit is charged against the highest offset
    // sent (RFC 9000 4.1), and losing a frame does not un-send those offsets. Decrementing made
    // the sender believe it had credit it did not have, so after enough losses it sent past the
    // receiver's advertised limit and the receiver aborted with FLOW_CONTROL_ERROR -- which is
    // why this only ever bit at small windows, where the credit is tight.
    sendQueue.dataLost(B(offset), B(length));
    stats->getMod()->emit(sendBufferUnsentAppDataStat, sendQueue.getTotalDataLengthToSend());
}

void Stream::streamDataAcked(uint64_t offset, uint64_t length)
{
    sendQueue.dataAcked(B(offset), B(length));
}

void Stream::bufferReceivedData(Ptr<const Chunk> data, uint64_t offset)
{
    //Handling unordered stream frames
    receiveQueue->push(data, offset);
}

void Stream::processFlowControlResponder(uint64_t dataSize)
{
    streamFlowControlResponder->updateConsumedData(dataSize);

    if (streamFlowControlResponder->isSendMaxDataFrame()){
        auto maxStreamDataFrame = streamFlowControlResponder->generateMaxDataFrame();
        connection->getControlQueue()->push_back(maxStreamDataFrame);
     }
}

void Stream::updateHighestRecievedOffset(uint64_t offset){
    streamFlowControlResponder->updateHighestRecievedOffset(offset);
}

uint64_t Stream::getHighestRecievedOffset(){
    return streamFlowControlResponder->getHighestRecievedOffset();
}

bool Stream::hasDataForApp()
{
    return receiveQueue->hasDataForApp();
}

uint64_t Stream::getAvailableDataSizeForApp()
{
    return B(receiveQueue->reorderBuffer.getAvailableDataLength()).get();
}

Ptr<const Chunk> Stream::getDataForApp(B dataSize)
{
    Ptr<const Chunk> chunk = receiveQueue->pop(dataSize);
    auto chunkSize = B(chunk->getChunkLength()).get();

    consumedByApp += chunkSize;

    ConnectionFlowControlResponder *connectionFlowControlResponder = connection->getConnectionFlowControlResponder();
    connectionFlowControlResponder->updateConsumedData(chunkSize);

    if (connectionFlowControlResponder->isSendMaxDataFrame()){
        auto maxDataFrame = connectionFlowControlResponder->generateMaxDataFrame();
        connection->getControlQueue()->push_back(maxDataFrame);
    }

    processFlowControlResponder(chunkSize);
    return chunk;
}

uint64_t Stream::checkAndGetAvailableRwnd()
{
    //check if connection flow control allowed to send Data
    ConnectionFlowController *connectionFlowController = connection->getConnectionFlowController();
    if(connectionFlowController->getAvailableRwnd()==0  && !connectionFlowController->isDataBlockedFrameWasSend()){
        auto blockedFrame = connectionFlowController->generateDataBlockFrame();
        connection->getControlQueue()->push_back(blockedFrame);
    }

    //check if stream flow control allowed to send Data
     if (streamFlowController->getAvailableRwnd() == 0 && !streamFlowController->isDataBlockedFrameWasSend()){
         auto blockedFrame = streamFlowController->generateDataBlockFrame();
         connection->getControlQueue()->push_back(blockedFrame);
     }
    EV_DEBUG << "checkAndGetAvailableRwnd for stream " << id << " - remaining flow control credits: connection: " << connectionFlowController->getAvailableRwnd() << ", stream: " << streamFlowController->getAvailableRwnd() << endl;
    return (std::min(connectionFlowController->getAvailableRwnd(), streamFlowController->getAvailableRwnd()));
}

bool Stream::isAllowedToReceivedData(uint64_t dataSize)
{
    if(connection->getRoundConsumedDataValue()){
        auto maxStreamDataSizeInQuicPacket = connection->getPath()->getMaxQuicPacketSize() - OneRttPacketHeader::SIZE;
        if(connection->getConnectionFlowControlResponder()->getRcvwnd() + maxStreamDataSizeInQuicPacket >= dataSize && streamFlowControlResponder->getRcvwnd() + maxStreamDataSizeInQuicPacket >= dataSize) return true;
        else {throw cRuntimeError("FLOW_CONTROL_ERROR");}
    }else{
        if(connection->getConnectionFlowControlResponder()->getRcvwnd() >= dataSize && streamFlowControlResponder->getRcvwnd() >= dataSize) return true;
        else {throw cRuntimeError("FLOW_CONTROL_ERROR");}
    }
}

void Stream::onDataBlockedFrameReceived(uint64_t streamDataLimit)
{
    streamFlowControlResponder->onDataBlockedFrameReceived(streamDataLimit);
}

void Stream::onMaxStreamDataFrameReceived(uint64_t maxStreamData)
{
    streamFlowController->onMaxFrameReceived(maxStreamData);
}

void Stream::onMaxStreamDataFrameLost()
{
    auto maxStreamDataFrame = streamFlowControlResponder->onMaxDataFrameLost();
    connection->getControlQueue()->push_back(maxStreamDataFrame);

// send retransmission of FC update immediately
//    this->connection->sendPackets();
}

void Stream::measureStreamRcvDataBytes(uint64_t dataLength)
{
    stats->getMod()->emit(streamRcvAppDataStat, dataLength);
}

} /* namespace quic */
} /* namespace inet */
