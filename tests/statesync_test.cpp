// Unit tests for the stage-3 StateSync / catch / neighbor-target packets.
// Links the REAL NetTransport.cpp (against winsock stubs), so both the wire
// format and the flag semantics are exercised.

#include "../src/NetTransport.h"

#include <cassert>
#include <cstdio>

using namespace HNCoop;

namespace
{
    // Convenience: encode then decode, returning false on a codec failure.
    bool RoundTrip(const NetPacket& in, NetPacket& out)
    {
        std::vector<uint8_t> bytes{};
        if (!NetCodec::Encode(in, bytes))
        {
            return false;
        }
        return NetCodec::Decode(bytes.data(), bytes.size(), out);
    }
} // namespace

int main()
{
    // --- 1. a StateSync packet carries the complete interactive state ---
    {
        NetPacket sync{};
        sync.Type = NetPacketType::StateSync;
        sync.ActorName = "Door_3";
        sync.ActorHash = NetCodec::HashName(sync.ActorName);
        sync.LocationX = 100.0f;
        sync.LocationY = 200.0f;
        sync.LocationZ = 300.0f;
        sync.bActive = true;
        sync.StateFlags = StateFlagOpen | StateFlagLocked;

        NetPacket out{};
        assert(RoundTrip(sync, out));
        assert(out.Type == NetPacketType::StateSync);
        assert(out.StateFlags == (StateFlagOpen | StateFlagLocked));
        assert((out.StateFlags & StateFlagOpen) != 0);
        assert((out.StateFlags & StateFlagLocked) != 0);
        assert((out.StateFlags & StateFlagPickup) == 0);
        assert(out.bActive == true);
    }

    // --- 2. each state flag is independent and survives on its own ---
    {
        const uint8_t flags[] = {StateFlagOpen, StateFlagLocked, StateFlagPickup, StateFlagHidden};
        for (uint8_t flag : flags)
        {
            NetPacket p{};
            p.Type = NetPacketType::StateSync;
            p.ActorName = "X";
            p.StateFlags = flag;
            NetPacket out{};
            assert(RoundTrip(p, out));
            assert(out.StateFlags == flag);
        }
    }

    // --- 3. every combination of the four known flags round-trips ---
    {
        for (int mask = 0; mask < 16; ++mask)
        {
            NetPacket p{};
            p.Type = NetPacketType::StateSync;
            p.ActorName = "Combo";
            p.StateFlags = static_cast<uint8_t>(mask);
            NetPacket out{};
            assert(RoundTrip(p, out));
            assert(out.StateFlags == static_cast<uint8_t>(mask));
        }
    }

    // --- 4. a StateSync has the same wire size as a normal interaction ---
    {
        NetPacket sync{};
        sync.Type = NetPacketType::StateSync;
        sync.ActorName = "Door_3";

        NetPacket door{};
        door.Type = NetPacketType::DoorInteract;
        door.ActorName = "Door_3";

        std::vector<uint8_t> a{};
        std::vector<uint8_t> b{};
        assert(NetCodec::Encode(sync, a));
        assert(NetCodec::Encode(door, b));
        assert(a.size() == b.size());
    }

    // --- 5. the catch / respawn packet carries the respawn position ---
    {
        NetPacket respawn{};
        respawn.Type = NetPacketType::PlayerRespawn;
        respawn.ActorName = "Player_1";
        respawn.LocationX = -10.0f;
        respawn.LocationY = 20.0f;
        respawn.LocationZ = 30.0f;
        respawn.bActive = true; // true == the respawn succeeded

        NetPacket out{};
        assert(RoundTrip(respawn, out));
        assert(out.Type == NetPacketType::PlayerRespawn);
        assert(out.ActorName == "Player_1");
        assert(out.LocationX == -10.0f);
        assert(out.LocationY == 20.0f);
        assert(out.LocationZ == 30.0f);
        assert(out.bActive == true);
    }

    // --- 6. a neighbor-target packet identifies the chased player ---
    {
        NetPacket target{};
        target.Type = NetPacketType::NeighborTarget;
        target.ActorName = "Player_2";
        target.ActorHash = NetCodec::HashName(target.ActorName);
        target.LocationX = 5.0f;

        NetPacket out{};
        assert(RoundTrip(target, out));
        assert(out.Type == NetPacketType::NeighborTarget);
        assert(out.ActorName == "Player_2");
        assert(out.ActorHash == NetCodec::HashName("Player_2"));
    }

    // --- 7. all stage-3 packet types are distinct values (no enum collision) ---
    {
        assert(static_cast<uint8_t>(NetPacketType::StateSync) !=
               static_cast<uint8_t>(NetPacketType::PlayerCaught));
        assert(static_cast<uint8_t>(NetPacketType::PlayerCaught) !=
               static_cast<uint8_t>(NetPacketType::PlayerRespawn));
        assert(static_cast<uint8_t>(NetPacketType::PlayerRespawn) !=
               static_cast<uint8_t>(NetPacketType::NeighborTarget));
        assert(static_cast<uint8_t>(NetPacketType::NeighborTarget) !=
               static_cast<uint8_t>(NetPacketType::StateSync));
    }

    // --- 8. the protocol version was bumped for the new trailer byte ---
    {
        NetPacket p{};
        p.Type = NetPacketType::StateSync;
        p.ActorName = "V";
        std::vector<uint8_t> bytes{};
        assert(NetCodec::Encode(p, bytes));
        assert(bytes.size() >= 4);
        assert(bytes[2] == NetProtocolVersion); // version byte at offset 2
        assert(NetProtocolVersion == 2);
    }

    // --- 9. dedup treats a repeated StateSync as a duplicate ---
    {
        auto& t = NetTransport::Get();
        NetPacket s{};
        s.Type = NetPacketType::StateSync;
        s.SenderId = 1234;
        s.Sequence = 50;
        assert(!t.IsDuplicate(s));
        assert(t.IsDuplicate(s)); // the periodic timer must not re-apply it
    }

    std::printf("statesync_test: all StateSync / catch / target packet checks passed\n");
    return 0;
}
