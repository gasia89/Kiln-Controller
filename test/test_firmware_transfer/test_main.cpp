#include <string.h>
#include <unity.h>
#include <vector>

#include "FirmwareTransfer.h"

// Runs the controller's sender against the remote's receiver over a simulated ESP-NOW link that can drop,
// duplicate, and delay messages, and checks the remote ends up with exactly the original image.

namespace {
enum class Kind { Offer, Chunk, Finish, OfferReply, ChunkAck, Result };

struct Message {
    Kind kind = Kind::Offer;
    uint32_t id = 0;
    uint32_t value = 0; // total size, offset, or next offset
    FirmwareTransferStatus status = FirmwareTransferStatus::Ok;
    std::vector<uint8_t> data;
    uint32_t deliverAt = 0;
};

struct Random {
    uint32_t state;
    uint32_t next() {
        state = state * 1664525U + 1013904223U;
        return state >> 8;
    }
    bool chance(uint32_t percent) { return next() % 100U < percent; }
};

struct Link {
    Random random{12345};
    uint32_t dropPercent = 0;
    uint32_t duplicatePercent = 0;
    uint32_t maxDelayMs = 2;
    std::vector<Message> inFlight;

    void send(Message message, uint32_t nowMs) {
        if (random.chance(dropPercent)) return;
        message.deliverAt = nowMs + 1 + random.next() % maxDelayMs;
        inFlight.push_back(message);
        if (random.chance(duplicatePercent)) {
            message.deliverAt = nowMs + 1 + random.next() % (maxDelayMs * 2);
            inFlight.push_back(message);
        }
    }
    std::vector<Message> due(uint32_t nowMs) {
        std::vector<Message> ready;
        for (size_t i = 0; i < inFlight.size();) {
            if (inFlight[i].deliverAt <= nowMs) {
                ready.push_back(inFlight[i]);
                inFlight.erase(inFlight.begin() + static_cast<long>(i));
            } else {
                ++i;
            }
        }
        return ready;
    }
};

// The remote: receiver logic plus a "flash" that the accepted bytes are written to.
struct Remote {
    FirmwareTransferReceiver receiver;
    std::vector<uint8_t> flash;
    uint32_t slotSize = 1900000;
    bool silent = false;

    bool handle(const Message& in, Message& out) {
        if (silent) return false;
        out.id = in.id;
        switch (in.kind) {
        case Kind::Offer: {
            const bool fresh = receiver.isNewOffer(in.id);
            out.kind = Kind::OfferReply;
            out.status = receiver.onOffer(in.id, in.value, slotSize);
            if (fresh && out.status == FirmwareTransferStatus::Ok) flash.clear();
            return true;
        }
        case Kind::Chunk:
            out.kind = Kind::ChunkAck;
            if (!receiver.knows(in.id)) {
                out.status = FirmwareTransferStatus::UnknownTransfer;
                return true;
            }
            if (receiver.acceptChunk(in.id, in.value, in.data.data(), static_cast<uint16_t>(in.data.size()))) {
                flash.insert(flash.end(), in.data.begin(), in.data.end());
            }
            out.value = receiver.nextOffset();
            return true;
        case Kind::Finish:
            out.kind = Kind::Result;
            if (receiver.finished() && receiver.knows(in.id)) {
                out.status = FirmwareTransferStatus::Ok; // resent finish after our result was lost
                return true;
            }
            out.status = receiver.onFinish(in.id);
            if (out.status == FirmwareTransferStatus::Ok) receiver.markFinished();
            return true;
        default:
            return false;
        }
    }
};

std::vector<uint8_t> makeImage(size_t size, const char* identity) {
    std::vector<uint8_t> image(size);
    Random random{777};
    for (auto& byte : image) byte = static_cast<uint8_t>(random.next());
    if (identity != nullptr) memcpy(image.data() + size / 3, identity, strlen(identity));
    return image;
}

const char* kIdentity = KILNMANAGER_REMOTE_FIRMWARE_PREFIX "0.2.0;";

// Runs a transfer to completion or failure; returns the simulated time taken.
uint32_t run(FirmwareTransferSender& sender, Remote& remote, Link& toRemote, Link& toController, const std::vector<uint8_t>& image,
             uint32_t limitMs = 20UL * 60UL * 1000UL) {
    sender.start(42, static_cast<uint32_t>(image.size()), 0);
    uint32_t now = 0;
    for (; now < limitMs && sender.inProgress(); ++now) {
        for (const Message& in : toRemote.due(now)) {
            Message out;
            out.kind = Kind::OfferReply;
            if (remote.handle(in, out)) toController.send(out, now);
        }
        for (const Message& in : toController.due(now)) {
            if (in.kind == Kind::OfferReply) sender.onOfferReply(in.id, in.status);
            if (in.kind == Kind::ChunkAck) sender.onChunkAck(in.id, in.value, in.status);
            if (in.kind == Kind::Result) sender.onResult(in.id, in.status);
        }
        const FirmwareTransferSend send = sender.update(now);
        if (send.kind == FirmwareTransferSendKind::None) continue;
        Message out;
        out.kind = Kind::Offer;
        out.id = sender.transferId();
        if (send.kind == FirmwareTransferSendKind::Offer) {
            out.value = sender.totalSize();
        } else if (send.kind == FirmwareTransferSendKind::Chunk) {
            out.kind = Kind::Chunk;
            out.value = send.offset;
            out.data.assign(image.begin() + send.offset, image.begin() + send.offset + send.length);
        } else {
            out.kind = Kind::Finish;
        }
        toRemote.send(out, now);
    }
    return now;
}
}

void setUp() {}
void tearDown() {}

void test_clean_link_delivers_exact_image() {
    FirmwareTransferSender sender;
    Remote remote;
    Link toRemote, toController;
    const std::vector<uint8_t> image = makeImage(50000, kIdentity);
    run(sender, remote, toRemote, toController, image);
    TEST_ASSERT_EQUAL(static_cast<int>(FirmwareTransferState::Succeeded), static_cast<int>(sender.state()));
    TEST_ASSERT_TRUE(remote.flash == image);
    TEST_ASSERT_EQUAL_STRING("0.2.0", remote.receiver.incomingVersion());
    TEST_ASSERT_EQUAL_UINT8(100, sender.progressPercent());
}

void test_lossy_link_still_delivers_exact_image() {
    FirmwareTransferSender sender;
    Remote remote;
    Link toRemote, toController;
    for (Link* link : {&toRemote, &toController}) {
        link->dropPercent = 20;
        link->duplicatePercent = 10;
        link->maxDelayMs = 120;
    }
    toController.random.state = 999;
    const std::vector<uint8_t> image = makeImage(60001, kIdentity); // odd size: short last chunk
    run(sender, remote, toRemote, toController, image);
    TEST_ASSERT_EQUAL(static_cast<int>(FirmwareTransferState::Succeeded), static_cast<int>(sender.state()));
    TEST_ASSERT_TRUE(remote.flash == image);
}

void test_image_without_remote_identity_is_refused_at_finish() {
    FirmwareTransferSender sender;
    Remote remote;
    Link toRemote, toController;
    const std::vector<uint8_t> image = makeImage(20000, KILNMANAGER_REMOTE_FIRMWARE_PREFIX "\0x;"); // search string only
    run(sender, remote, toRemote, toController, image);
    TEST_ASSERT_EQUAL(static_cast<int>(FirmwareTransferState::Failed), static_cast<int>(sender.state()));
    TEST_ASSERT_EQUAL(static_cast<int>(FirmwareTransferFailure::RemoteError), static_cast<int>(sender.failure()));
    TEST_ASSERT_EQUAL(static_cast<int>(FirmwareTransferStatus::WrongImage), static_cast<int>(sender.remoteStatus()));
    TEST_ASSERT_FALSE(remote.receiver.finished());
}

void test_too_large_image_is_refused_at_offer() {
    FirmwareTransferSender sender;
    Remote remote;
    remote.slotSize = 10000;
    Link toRemote, toController;
    const std::vector<uint8_t> image = makeImage(20000, kIdentity);
    run(sender, remote, toRemote, toController, image);
    TEST_ASSERT_EQUAL(static_cast<int>(FirmwareTransferFailure::Refused), static_cast<int>(sender.failure()));
    TEST_ASSERT_EQUAL(static_cast<int>(FirmwareTransferStatus::TooLarge), static_cast<int>(sender.remoteStatus()));
    TEST_ASSERT_TRUE(remote.flash.empty());
}

void test_remote_without_update_slot_is_refused() {
    FirmwareTransferSender sender;
    Remote remote;
    remote.slotSize = 0;
    Link toRemote, toController;
    run(sender, remote, toRemote, toController, makeImage(1000, kIdentity));
    TEST_ASSERT_EQUAL(static_cast<int>(FirmwareTransferStatus::NoUpdateSlot), static_cast<int>(sender.remoteStatus()));
}

void test_silent_remote_times_out() {
    FirmwareTransferSender sender;
    Remote remote;
    remote.silent = true;
    Link toRemote, toController;
    const uint32_t took = run(sender, remote, toRemote, toController, makeImage(1000, kIdentity));
    TEST_ASSERT_EQUAL(static_cast<int>(FirmwareTransferFailure::NoResponse), static_cast<int>(sender.failure()));
    TEST_ASSERT_TRUE(took < 70000); // 21 offers at 3 s
}

void test_remote_going_silent_mid_transfer_times_out() {
    FirmwareTransferSender sender;
    FirmwareTransferReceiver receiver;
    sender.start(7, 1000, 0);
    sender.update(0);
    sender.onOfferReply(7, FirmwareTransferStatus::Ok);
    TEST_ASSERT_EQUAL(static_cast<int>(FirmwareTransferSendKind::Chunk), static_cast<int>(sender.update(1).kind));
    uint32_t now = 1;
    while (sender.inProgress() && now < 100000) {
        sender.update(++now); // no acknowledgements arrive
    }
    TEST_ASSERT_EQUAL(static_cast<int>(FirmwareTransferFailure::NoResponse), static_cast<int>(sender.failure()));
    TEST_ASSERT_TRUE(now < 7000); // 21 chunk attempts at 300 ms
}

void test_cancel_stops_sending() {
    FirmwareTransferSender sender;
    sender.start(1, 1000, 0);
    sender.cancel();
    TEST_ASSERT_EQUAL(static_cast<int>(FirmwareTransferFailure::Cancelled), static_cast<int>(sender.failure()));
    TEST_ASSERT_EQUAL(static_cast<int>(FirmwareTransferSendKind::None), static_cast<int>(sender.update(10000).kind));
}

void test_receiver_takes_bytes_only_in_order() {
    FirmwareTransferReceiver receiver;
    TEST_ASSERT_EQUAL(static_cast<int>(FirmwareTransferStatus::Ok), static_cast<int>(receiver.onOffer(5, 400, 1000)));
    uint8_t data[200] = {};
    TEST_ASSERT_FALSE(receiver.acceptChunk(5, 200, data, 200)); // ahead of what we have
    TEST_ASSERT_TRUE(receiver.acceptChunk(5, 0, data, 200));
    TEST_ASSERT_FALSE(receiver.acceptChunk(5, 0, data, 200));   // duplicate
    TEST_ASSERT_FALSE(receiver.acceptChunk(6, 200, data, 200)); // other transfer
    TEST_ASSERT_FALSE(receiver.acceptChunk(5, 200, data, 201)); // oversize chunk
    TEST_ASSERT_TRUE(receiver.acceptChunk(5, 200, data, 200));
    TEST_ASSERT_EQUAL_UINT32(400, receiver.nextOffset());
    TEST_ASSERT_FALSE(receiver.acceptChunk(5, 400, data, 1)); // past the end
    TEST_ASSERT_EQUAL(static_cast<int>(FirmwareTransferStatus::WrongImage), static_cast<int>(receiver.onFinish(5)));
}

void test_new_offer_replaces_unfinished_transfer() {
    FirmwareTransferReceiver receiver;
    uint8_t data[100] = {};
    receiver.onOffer(1, 300, 1000);
    receiver.acceptChunk(1, 0, data, 100);
    TEST_ASSERT_EQUAL(static_cast<int>(FirmwareTransferStatus::Ok), static_cast<int>(receiver.onOffer(1, 300, 1000))); // resent offer
    TEST_ASSERT_EQUAL_UINT32(100, receiver.nextOffset());
    receiver.onOffer(2, 300, 1000);
    TEST_ASSERT_EQUAL_UINT32(0, receiver.nextOffset());
    TEST_ASSERT_EQUAL(static_cast<int>(FirmwareTransferStatus::Incomplete), static_cast<int>(receiver.onFinish(2)));
    TEST_ASSERT_EQUAL(static_cast<int>(FirmwareTransferStatus::UnknownTransfer), static_cast<int>(receiver.onFinish(1)));
}

void test_sender_ignores_duplicate_ack_and_rewinds_on_lower_ack() {
    FirmwareTransferSender sender;
    sender.start(9, 1000, 0);
    sender.update(0);
    sender.onOfferReply(9, FirmwareTransferStatus::Ok);
    sender.update(1);                                    // chunk 0
    sender.onChunkAck(9, 200, FirmwareTransferStatus::Ok);
    TEST_ASSERT_EQUAL_UINT32(200, sender.update(2).offset);
    sender.onChunkAck(9, 200, FirmwareTransferStatus::Ok); // late duplicate: no immediate resend
    TEST_ASSERT_EQUAL(static_cast<int>(FirmwareTransferSendKind::None), static_cast<int>(sender.update(3).kind));
    sender.onChunkAck(9, 0, FirmwareTransferStatus::Ok);   // remote lost data: go back
    TEST_ASSERT_EQUAL_UINT32(0, sender.update(4).offset);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_clean_link_delivers_exact_image);
    RUN_TEST(test_lossy_link_still_delivers_exact_image);
    RUN_TEST(test_image_without_remote_identity_is_refused_at_finish);
    RUN_TEST(test_too_large_image_is_refused_at_offer);
    RUN_TEST(test_remote_without_update_slot_is_refused);
    RUN_TEST(test_silent_remote_times_out);
    RUN_TEST(test_remote_going_silent_mid_transfer_times_out);
    RUN_TEST(test_cancel_stops_sending);
    RUN_TEST(test_receiver_takes_bytes_only_in_order);
    RUN_TEST(test_new_offer_replaces_unfinished_transfer);
    RUN_TEST(test_sender_ignores_duplicate_ack_and_rewinds_on_lower_ack);
    return UNITY_END();
}
