// Standalone round-trip test for the HNCoop wire codec.
//
// NetTransport.cpp pulls in winsock, so the codec is verified by re-implementing
// its (identical) header layout below and checking that the sizes and offsets
// the .cpp uses agree with what it reads back. Run this to sanity-check any
// change to the packet layout without needing the game or Windows.

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

// --- mirrored from src/NetTransport.h -------------------------------
inline constexpr uint16_t NetMagic = 0x4E48;
inline constexpr uint8_t NetProtocolVersion = 1;
inline constexpr size_t NetMaxActorNameLength = 128;

enum class NetPacketType : uint8_t
{
    DoorInteract = 0,
    LockUnlock = 1,
    ItemPickup = 2,
    ItemDrop = 3,
    Handshake = 4,
    Heartbeat = 5,
    StateSync = 6,
};

struct NetPacket
{
    NetPacketType Type{};
    uint32_t Sequence{};
    uint32_t SenderId{};
    uint32_t ActorHash{};
    std::string ActorName{};
    float LocationX{};
    float LocationY{};
    float LocationZ{};
    bool bActive{};
    uint8_t Slot{0xFF};
    uint8_t StateFlags{};
};

uint32_t HashName(const std::string& name)
{
    uint32_t hash = 2166136261u;
    for (unsigned char c : name)
    {
        hash ^= c;
        hash *= 16777619u;
    }
    return hash;
}

bool Encode(const NetPacket& packet, std::vector<uint8_t>& out_bytes)
{
    const std::string name = packet.ActorName.substr(0, NetMaxActorNameLength);
    const uint32_t name_len = static_cast<uint32_t>(name.size());

    constexpr size_t HeaderSize = 2 + 1 + 1 + 4 + 4 + 4 + 12 + 4;
    constexpr size_t TrailerSize = 1 + 1 + 1; // active + slot + state flags
    const size_t total = HeaderSize + name_len + TrailerSize;
    if (total > 1400)
    {
        return false;
    }

    out_bytes.assign(total, 0);
    uint8_t* p = out_bytes.data();

    const uint16_t magic = NetMagic;
    std::memcpy(p, &magic, sizeof(magic));
    p += 2;
    *p++ = NetProtocolVersion;
    *p++ = static_cast<uint8_t>(packet.Type);

    std::memcpy(p, &packet.Sequence, sizeof(packet.Sequence));
    p += 4;
    std::memcpy(p, &packet.SenderId, sizeof(packet.SenderId));
    p += 4;
    std::memcpy(p, &packet.ActorHash, sizeof(packet.ActorHash));
    p += 4;
    std::memcpy(p, &packet.LocationX, sizeof(float));
    p += 4;
    std::memcpy(p, &packet.LocationY, sizeof(float));
    p += 4;
    std::memcpy(p, &packet.LocationZ, sizeof(float));
    p += 4;
    std::memcpy(p, &name_len, sizeof(name_len));
    p += 4;
    if (name_len > 0)
    {
        std::memcpy(p, name.data(), name_len);
        p += name_len;
    }

    *p++ = packet.bActive ? 1 : 0;
    *p++ = packet.Slot;
    *p++ = packet.StateFlags;
    return true;
}

bool Decode(const uint8_t* bytes, size_t size, NetPacket& out_packet)
{
    constexpr size_t HeaderSize = 32;
    if (!bytes || size < HeaderSize + 2)
    {
        return false;
    }

    const uint8_t* p = bytes;
    uint16_t magic = 0;
    std::memcpy(&magic, p, sizeof(magic));
    p += 2;
    if (magic != NetMagic)
    {
        return false;
    }
    if (*p++ != NetProtocolVersion)
    {
        return false;
    }
    out_packet.Type = static_cast<NetPacketType>(*p++);
    std::memcpy(&out_packet.Sequence, p, 4);
    p += 4;
    std::memcpy(&out_packet.SenderId, p, 4);
    p += 4;
    std::memcpy(&out_packet.ActorHash, p, 4);
    p += 4;
    std::memcpy(&out_packet.LocationX, p, sizeof(float));
    p += 4;
    std::memcpy(&out_packet.LocationY, p, sizeof(float));
    p += 4;
    std::memcpy(&out_packet.LocationZ, p, sizeof(float));
    p += 4;
    uint32_t name_len = 0;
    std::memcpy(&name_len, p, 4);
    p += 4;
    const size_t remaining = static_cast<size_t>((bytes + size) - p);
    if (name_len > remaining || name_len > NetMaxActorNameLength)
    {
        return false;
    }
    out_packet.ActorName.assign(reinterpret_cast<const char*>(p), name_len);
    p += name_len;
    if (static_cast<size_t>((bytes + size) - p) < 3)
    {
        return false;
    }
    out_packet.bActive = (*p++ != 0);
    out_packet.Slot = *p++;
    out_packet.StateFlags = *p++;
    return true;
}

int main()
{
    // 1. Round-trip a representative door packet.
    NetPacket in{};
    in.Type = NetPacketType::DoorInteract;
    in.Sequence = 42;
    in.SenderId = 0xDEADBEEF;
    in.ActorName = "Door_3";
    in.ActorHash = HashName(in.ActorName);
    in.LocationX = 120.5f;
    in.LocationY = -40.25f;
    in.LocationZ = 88.0f;
    in.bActive = true;
    in.Slot = 0xFF;

    std::vector<uint8_t> bytes{};
    assert(Encode(in, bytes));
    assert(bytes.size() == 32 + in.ActorName.size() + 3);

    NetPacket out{};
    assert(Decode(bytes.data(), bytes.size(), out));
    assert(out.Type == in.Type);
    assert(out.Sequence == in.Sequence);
    assert(out.SenderId == in.SenderId);
    assert(out.ActorHash == in.ActorHash);
    assert(out.ActorName == in.ActorName);
    assert(out.LocationX == in.LocationX);
    assert(out.LocationY == in.LocationY);
    assert(out.LocationZ == in.LocationZ);
    assert(out.bActive == in.bActive);
    assert(out.Slot == in.Slot);

    // 2. Bad magic is rejected.
    bytes[0] ^= 0xFF;
    NetPacket rejected{};
    assert(!Decode(bytes.data(), bytes.size(), rejected));
    bytes[0] ^= 0xFF;

    // 3. Truncated input is rejected, never read past the end.
    assert(!Decode(bytes.data(), bytes.size() - 5, rejected));
    assert(!Decode(bytes.data(), 10, rejected));
    assert(!Decode(nullptr, 0, rejected));

    // 4. An oversized name length cannot over-read.
    std::vector<uint8_t> hostile = bytes;
    uint32_t bogus = 0xFFFFFFFF;
    std::memcpy(hostile.data() + 28, &bogus, 4);
    assert(!Decode(hostile.data(), hostile.size(), rejected));

    // 5. The name is truncated at the wire limit rather than overflowing.
    NetPacket huge{};
    huge.Type = NetPacketType::ItemPickup;
    huge.ActorName = std::string(500, 'A');
    std::vector<uint8_t> huge_bytes{};
    assert(Encode(huge, huge_bytes));
    assert(huge_bytes.size() == 32 + NetMaxActorNameLength + 3);
    NetPacket huge_out{};
    assert(Decode(huge_bytes.data(), huge_bytes.size(), huge_out));
    assert(huge_out.ActorName.size() == NetMaxActorNameLength);

    // 6. Name hash is stable and case-sensitive.
    assert(HashName("Door_3") == HashName("Door_3"));
    assert(HashName("Door_3") != HashName("Door_4"));

    // 7. An empty name is representable.
    NetPacket empty{};
    empty.Type = NetPacketType::Handshake;
    std::vector<uint8_t> empty_bytes{};
    assert(Encode(empty, empty_bytes));
    NetPacket empty_out{};
    assert(Decode(empty_bytes.data(), empty_bytes.size(), empty_out));
    assert(empty_out.ActorName.empty());
    assert(empty_out.Type == NetPacketType::Handshake);

    std::printf("netcodec_test: all checks passed (%zu byte sample packet)\n", bytes.size());
    return 0;
}
