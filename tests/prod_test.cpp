// Links the REAL NetTransport.cpp (against winsock stubs) so the production
// codec and sequence logic are exercised, not a copy of them.

#include "../src/NetTransport.h"

#include <cassert>
#include <cstdio>

int main()
{
    using namespace HNCoop;

    constexpr size_t kHeader = 32;
    constexpr size_t kTrailer = 3; // active + slot + state flags

    // --- 1. codec round-trip, via the production implementation ---
    NetPacket in{};
    in.Type = NetPacketType::DoorInteract;
    in.Sequence = 7;
    in.SenderId = 0x1234;
    in.ActorName = "Door_3";
    in.ActorHash = NetCodec::HashName(in.ActorName);
    in.LocationX = 1.5f;
    in.LocationY = -2.5f;
    in.LocationZ = 3.5f;
    in.bActive = true;
    in.Slot = 0xFF;
    in.StateFlags = StateFlagOpen | StateFlagLocked;

    std::vector<uint8_t> bytes{};
    assert(NetCodec::Encode(in, bytes));
    assert(bytes.size() == kHeader + in.ActorName.size() + kTrailer);

    NetPacket out{};
    assert(NetCodec::Decode(bytes.data(), bytes.size(), out));
    assert(out.Type == in.Type);
    assert(out.Sequence == in.Sequence);
    assert(out.SenderId == in.SenderId);
    assert(out.ActorName == in.ActorName);
    assert(out.ActorHash == in.ActorHash);
    assert(out.LocationX == in.LocationX);
    assert(out.LocationY == in.LocationY);
    assert(out.LocationZ == in.LocationZ);
    assert(out.bActive == in.bActive);
    assert(out.Slot == in.Slot);
    assert(out.StateFlags == in.StateFlags);

    // --- 2. StateSync packet (item 1 of stage 3) ---
    {
        NetPacket sync{};
        sync.Type = NetPacketType::StateSync;
        sync.SenderId = 42;
        sync.ActorName = "Window_1";
        sync.ActorHash = NetCodec::HashName(sync.ActorName);
        sync.LocationX = 10.0f;
        sync.LocationY = 20.0f;
        sync.LocationZ = 30.0f;
        sync.bActive = true;
        sync.StateFlags = StateFlagOpen | StateFlagHidden;

        std::vector<uint8_t> sync_bytes{};
        assert(NetCodec::Encode(sync, sync_bytes));

        NetPacket sync_out{};
        assert(NetCodec::Decode(sync_bytes.data(), sync_bytes.size(), sync_out));
        assert(sync_out.Type == NetPacketType::StateSync);
        assert(sync_out.ActorName == "Window_1");
        assert(sync_out.bActive == true);
        assert(sync_out.StateFlags == (StateFlagOpen | StateFlagHidden));
        assert(!(sync_out.StateFlags & StateFlagLocked));
        assert(!(sync_out.StateFlags & StateFlagPickup));
    }

    // --- 3. every new packet type survives the wire ---
    {
        const NetPacketType types[] = {
                NetPacketType::PlayerCaught,
                NetPacketType::PlayerRespawn,
                NetPacketType::NeighborTarget,
        };
        for (NetPacketType type : types)
        {
            NetPacket p{};
            p.Type = type;
            p.ActorName = "Player";
            p.LocationX = -1.0f;
            p.LocationY = 2.0f;
            p.LocationZ = 3.0f;

            std::vector<uint8_t> b{};
            assert(NetCodec::Encode(p, b));
            NetPacket r{};
            assert(NetCodec::Decode(b.data(), b.size(), r));
            assert(r.Type == type);
            assert(r.ActorName == "Player");
            assert(r.LocationZ == 3.0f);
        }
    }

    // --- 4. state flags are a full byte (all 8 bits must round-trip) ---
    {
        for (int flags = 0; flags <= 0xFF; ++flags)
        {
            NetPacket p{};
            p.Type = NetPacketType::StateSync;
            p.ActorName = "A";
            p.StateFlags = static_cast<uint8_t>(flags);
            std::vector<uint8_t> b{};
            assert(NetCodec::Encode(p, b));
            NetPacket r{};
            assert(NetCodec::Decode(b.data(), b.size(), r));
            assert(r.StateFlags == static_cast<uint8_t>(flags));
        }
    }

    // --- 5. malformed input is rejected ---
    assert(!NetCodec::Decode(bytes.data(), 5, out));
    assert(!NetCodec::Decode(nullptr, 0, out));
    // truncated exactly one byte short of the trailer must fail, not over-read
    assert(!NetCodec::Decode(bytes.data(), bytes.size() - 1, out));

    // --- 6. a bogus name length cannot over-read ---
    {
        std::vector<uint8_t> hostile = bytes;
        uint32_t bogus = 0xFFFFFFFF;
        std::memcpy(hostile.data() + 28, &bogus, 4);
        NetPacket rejected{};
        assert(!NetCodec::Decode(hostile.data(), hostile.size(), rejected));
    }

    // --- 7. hash stability ---
    assert(NetCodec::HashName("Door_3") == NetCodec::HashName("Door_3"));
    assert(NetCodec::HashName("Door_3") != NetCodec::HashName("Door_4"));

    // --- 8. name truncation at the wire limit ---
    {
        NetPacket huge{};
        huge.Type = NetPacketType::ItemPickup;
        huge.ActorName = std::string(500, 'A');
        std::vector<uint8_t> hb{};
        assert(NetCodec::Encode(huge, hb));
        assert(hb.size() == kHeader + NetMaxActorNameLength + kTrailer);
        NetPacket hr{};
        assert(NetCodec::Decode(hb.data(), hb.size(), hr));
        assert(hr.ActorName.size() == NetMaxActorNameLength);
    }

    // --- 9. sequence assign + dedup ---
    auto& t = NetTransport::Get();
    NetPacket p{};
    p.Type = NetPacketType::DoorInteract;
    t.AssignSequence(p);
    const uint32_t first = p.Sequence;
    NetPacket p2 = p;
    t.AssignSequence(p2);
    assert(p2.Sequence == first + 1);

    NetPacket d{};
    d.Type = NetPacketType::DoorInteract;
    d.SenderId = 99;
    d.Sequence = 1;
    assert(!t.IsDuplicate(d));
    assert(t.IsDuplicate(d));       // exact repeat
    d.Sequence = 0;
    assert(t.IsDuplicate(d));       // out-of-order (older)
    d.Sequence = 2;
    assert(!t.IsDuplicate(d));      // newer, accepted
    d.Sequence = 2;
    assert(t.IsDuplicate(d));       // repeat of newest

    // handshakes are never considered duplicates
    NetPacket h{};
    h.Type = NetPacketType::Handshake;
    h.SenderId = 5;
    h.Sequence = 0;
    assert(!t.IsDuplicate(h));
    assert(!t.IsDuplicate(h));

    std::printf("prod_test: production codec, StateSync + sequence/dedup checks passed\n");
    return 0;
}
