// HNCoop - lightweight UDP transport for the co-op session.
//
// Why a raw UDP socket instead of engine replication
// --------------------------------------------------
// Adding a UFUNCTION(Server, Reliable) to Hello Neighbor 1 is impossible from a
// mod: the engine's replication graph is built at compile time from the
// original exe, and we cannot regenerate the class layout. Interaction events
// therefore travel on a small side-channel of our own, while the engine keeps
// doing what it already does (pawn movement, actor Replicates flags).
//
// Protocol
// --------
// Every datagram is one packet:
//
//   offset  size  field
//   0       2     magic          "HN" (0x48 0x4E)
//   2       1     version        protocol version
//   3       1     type           NetPacketType
//   4       4     sequence       per-sender, wraps; used to drop duplicates
//   8       4     sender_id      random id generated per session
//   12      4     actor_hash     stable hash of the actor's name
//   16      12    location       actor world position (3 x float32)
//   28      4     name_len       byte length of the UTF-8 actor name
//   32      N     actor_name     UTF-8 actor name (GetName / GetFullName)
//   32+N    1     active         bool payload (door open / item held)
//   33+N    1     slot           inventory slot for ItemPickup, 0xFF = none
//
// The actor is identified three ways at once: a hash, its name string and its
// world position. The receiver tries the name first, then the hash, then falls
// back to "nearest actor of the same class within a radius" using the position,
// which is what makes this robust when instance names differ between peers (a
// server-side "Door_3" can be a client-side "Door_C_3" and still be matched).

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace HNCoop
{
    // ------------------------------------------------------------------
    // Protocol
    // ------------------------------------------------------------------

    inline constexpr uint16_t NetMagic = 0x4E48; // "HN" little-endian
    inline constexpr uint8_t NetProtocolVersion = 2;

    // Default side-channel port: UE4's listen port (7777) + 1.
    inline constexpr int CoopNetDefaultPort = 7778;

    // Upper bound for the actor name carried in a packet.
    inline constexpr size_t NetMaxActorNameLength = 128;

    enum class NetPacketType : uint8_t
    {
        DoorInteract = 0, // a door opened/closed
        LockUnlock = 1,   // a door lock was locked/unlocked with a key
        ItemPickup = 2,   // an item was picked up into a slot
        ItemDrop = 3,     // an item was dropped back into the world
        Handshake = 4,    // client -> server: "I am here, this is my id"
        Heartbeat = 5,    // periodic liveness, used to keep the peer list fresh
        StateSync = 6,    // server -> all: authoritative state of one actor
        PlayerCaught = 7, // server -> all: a player was caught by the Neighbor
        PlayerRespawn = 8,// server -> all: a caught player was respawned
        NeighborTarget = 9,// server -> all: which player the Neighbor chases
    };

    // One decoded/encoded packet.
    struct NetPacket
    {
        NetPacketType Type{};
        uint32_t Sequence{};
        uint32_t SenderId{};

        // Impact-point identification of the actor on the receiver.
        uint32_t ActorHash{};
        std::string ActorName{};
        float LocationX{};
        float LocationY{};
        float LocationZ{};

        // Interaction payload.
        bool bActive{};
        uint8_t Slot{0xFF};

        // StateSync payload: the full interacting state of the object, so a
        // client that missed an update can be brought back in line silently.
        //   Flags bit 0 - bIsOpen
        //   Flags bit 1 - bIsLocked
        //   Flags bit 2 - bIsPickup
        //   Flags bit 3 - bIsHidden / visibility
        uint8_t StateFlags{};
    };

    // Bit masks for NetPacket::StateFlags.
    inline constexpr uint8_t StateFlagOpen = 1u << 0;
    inline constexpr uint8_t StateFlagLocked = 1u << 1;
    inline constexpr uint8_t StateFlagPickup = 1u << 2;
    inline constexpr uint8_t StateFlagHidden = 1u << 3;

    // ------------------------------------------------------------------
    // Wire codec. Pure functions, no platform dependency, so they can be
    // unit-tested without a socket.
    // ------------------------------------------------------------------
    namespace NetCodec
    {
        // Serialises `packet` into `out_bytes`. Returns false when the packet
        // is too large to fit in a single datagram.
        bool Encode(const NetPacket& packet, std::vector<uint8_t>& out_bytes);

        // Deserialises `bytes`. Returns false on a short buffer, bad magic, a
        // version mismatch, or a malformed name length.
        bool Decode(const uint8_t* bytes, size_t size, NetPacket& out_packet);

        // Stable 32-bit hash of an actor name (FNV-1a), used to cross-check a
        // name match when the exact string differs.
        uint32_t HashName(std::string_view name);
    } // namespace NetCodec

    // ------------------------------------------------------------------
    // Socket backend.
    //
    // One instance per process. In server role it binds the listen port and
    // tracks every peer that has sent us a packet; in client role it sends to
    // the single configured server address.
    //
    // Threading contract:
    //   * StartServer/StartClient/Stop may be called from the game thread.
    //   * RecvLoop runs on its own std::thread and only touches the socket and
    //     the inbound queue -- never a UObject.
    //   * PopInbound is called from the game thread (EngineTick) and is the
    //     only place packets are handed to Unreal code.
    // ------------------------------------------------------------------
    class NetTransport
    {
      public:
        static NetTransport& Get();

        // Server role: bind `port` and start receiving.
        bool StartServer(int port = CoopNetDefaultPort);

        // Client role: remember the server address and start receiving (an
        // ephemeral local port is bound so the server's replies arrive).
        bool StartClient(std::string_view host, int port = CoopNetDefaultPort);

        void Stop();

        bool IsRunning() const { return m_running.load(); }
        bool IsServer() const { return m_role == Role::Server; }
        bool IsClient() const { return m_role == Role::Client; }

        // Sends `packet` to the peer it is meant for. In server role this goes
        // to every known peer; in client role to the server.
        bool Send(const NetPacket& packet);

        // Sends `packet` to one specific address (used by the server when it
        // wants to answer only the sender).
        bool SendToPeer(const NetPacket& packet, const std::string& ip, uint16_t port);

        // Game-thread side: drains the inbound queue.
        bool PopInbound(NetPacket& out_packet);

        // Game-thread side: remembers a peer (server role). Called when a
        // packet arrives from a new address.
        std::vector<std::string> GetPeerList() const;

        // Number of peers the server currently knows about.
        size_t PeerCount() const;

        // Set once per session; used to tag our own packets and to ignore our
        // own looped-back traffic.
        uint32_t GetLocalId() const { return m_local_id.load(); }

        // ------------------------------------------------------------------
        // Sequence handling. Public because it is pure bookkeeping with no
        // socket involvement, so it can be unit-tested on its own (see
        // tests/prod_test.cpp). Nothing outside the transport needs to call it
        // in normal operation.
        // ------------------------------------------------------------------

        // Assigns the next sequence number to an outgoing packet.
        void AssignSequence(NetPacket& packet);

        // Returns true when this packet is a duplicate of one already seen from
        // the same sender, so it can be dropped before it reaches the game
        // thread. UDP may deliver a datagram twice; applying a door toggle
        // twice would flip the door and flip it back.
        bool IsDuplicate(const NetPacket& packet);

      private:
        NetTransport() = default;
        ~NetTransport();

        enum class Role
        {
            None,
            Server,
            Client,
        };

        // Background receive loop.
        void RecvLoop();

        // Records/refreshes a peer (server role).
        void TouchPeer(const std::string& ip, uint16_t port);

        Role m_role{Role::None};
        std::atomic_bool m_running{false};
        std::atomic<uint32_t> m_local_id{0};

        // Outgoing sequence counter (per sender, monotonic).
        std::atomic<uint32_t> m_send_sequence{0};

        // Last accepted sequence per sender id, guarded by m_dedup_mutex.
        mutable std::mutex m_dedup_mutex{};
        std::vector<std::pair<uint32_t, uint32_t>> m_last_sequence{}; // (sender_id, sequence)

        // Platform socket handle is stored as uintptr_t so this header stays
        // free of winsock includes; the .cpp casts it to SOCKET.
        uintptr_t m_socket{static_cast<uintptr_t>(~0)};
        uint16_t m_bound_port{0};

        std::string m_server_ip{};
        uint16_t m_server_port{0};

        std::thread m_recv_thread{};

        // Inbound queue, drained on the game thread.
        mutable std::mutex m_inbound_mutex{};
        std::deque<NetPacket> m_inbound{};

        // Peer table (server role).
        mutable std::mutex m_peer_mutex{};
        std::vector<std::string> m_peers{}; // "ip:port"

        // Guards socket lifetime against the receive thread.
        std::mutex m_socket_mutex{};
    };
} // namespace HNCoop
