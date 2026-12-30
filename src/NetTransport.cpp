// HNCoop - UDP transport implementation (winsock2).
//
// Threading model
// ---------------
//   game thread  : StartServer/StartClient/Stop, Send, PopInbound
//   recv thread  : RecvLoop -> recvfrom -> NetCodec::Decode -> queue
//
// The receive thread never touches a UObject: it only decodes into plain
// structs and appends to a mutex-protected deque. All Unreal work (resolving
// the actor, applying state, calling ProcessEvent) happens on the game thread
// inside EngineTick, where it is safe.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "NetTransport.h"

#include <cstring>
#include <utility>
#include <string>

#include <winsock2.h>
#include <ws2tcpip.h>

namespace HNCoop
{
    namespace
    {
        // winsock startup is process-wide and ref-counted, so it is done once.
        bool EnsureWinsock()
        {
            static bool ok = []() {
                WSADATA data{};
                return WSAStartup(MAKEWORD(2, 2), &data) == 0;
            }();
            return ok;
        }

        // A socket is invalid when it equals INVALID_SOCKET, which the header
        // stores as ~0. Kept as a cast so the header stays platform-neutral.
        SOCKET ToSocket(uintptr_t handle)
        {
            return static_cast<SOCKET>(handle);
        }

        uintptr_t FromSocket(SOCKET socket)
        {
            return static_cast<uintptr_t>(socket);
        }

        // Splits "ip:port" back into its parts.
        void SplitPeer(const std::string& peer, std::string& out_ip, uint16_t& out_port)
        {
            const size_t colon = peer.rfind(':');
            if (colon == std::string::npos)
            {
                out_ip = peer;
                out_port = 0;
                return;
            }
            out_ip = peer.substr(0, colon);
            const int port = std::atoi(peer.c_str() + colon + 1);
            out_port = static_cast<uint16_t>(port < 0 ? 0 : port);
        }
    } // namespace

    // ------------------------------------------------------------------
    // Wire codec
    // ------------------------------------------------------------------

    namespace NetCodec
    {
        uint32_t HashName(std::string_view name)
        {
            // FNV-1a, 32-bit.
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

            constexpr size_t HeaderSize = 2 + 1 + 1 + 4 + 4 + 4 + 12 + 4; // 32
            constexpr size_t TrailerSize = 1 + 1 + 1;                      // active + slot + state flags
            const size_t total = HeaderSize + name_len + TrailerSize;
            if (total > 1400)
            {
                // Keep every packet comfortably inside a minimal-path MTU so
                // that IP fragmentation never becomes an issue.
                return false;
            }

            out_bytes.assign(total, 0);
            uint8_t* p = out_bytes.data();

            // Magic, version, type.
            const uint16_t magic = NetMagic;
            std::memcpy(p, &magic, sizeof(magic));
            p += 2;
            *p++ = NetProtocolVersion;
            *p++ = static_cast<uint8_t>(packet.Type);

            // Sequence, sender id.
            std::memcpy(p, &packet.Sequence, sizeof(packet.Sequence));
            p += 4;
            std::memcpy(p, &packet.SenderId, sizeof(packet.SenderId));
            p += 4;

            // Actor hash and location.
            std::memcpy(p, &packet.ActorHash, sizeof(packet.ActorHash));
            p += 4;
            std::memcpy(p, &packet.LocationX, sizeof(float));
            p += 4;
            std::memcpy(p, &packet.LocationY, sizeof(float));
            p += 4;
            std::memcpy(p, &packet.LocationZ, sizeof(float));
            p += 4;

            // Name length + name bytes.
            std::memcpy(p, &name_len, sizeof(name_len));
            p += 4;
            if (name_len > 0)
            {
                std::memcpy(p, name.data(), name_len);
                p += name_len;
            }

            // Trailer.
            *p++ = packet.bActive ? 1 : 0;
            *p++ = packet.Slot;
            *p++ = packet.StateFlags;

            return true;
        }

        bool Decode(const uint8_t* bytes, size_t size, NetPacket& out_packet)
        {
            constexpr size_t HeaderSize = 32;
            constexpr size_t TrailerSize = 3; // active + slot + state flags
            if (!bytes || size < HeaderSize + TrailerSize)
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

            // A truncated or hostile name length must not over-read.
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
    } // namespace NetCodec

    // ------------------------------------------------------------------
    // Lifecycle
    // ------------------------------------------------------------------

    NetTransport& NetTransport::Get()
    {
        static NetTransport instance{};
        return instance;
    }

    NetTransport::~NetTransport()
    {
        Stop();
    }

    bool NetTransport::StartServer(int port)
    {
        Stop();

        if (!EnsureWinsock())
        {
            return false;
        }

        SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (sock == INVALID_SOCKET)
        {
            return false;
        }

        // A short receive timeout lets Stop() interrupt the recv loop without
        // needing to forcibly close a socket a blocking call is sitting on.
        DWORD timeout_ms = 200;
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = INADDR_ANY;
        addr.sin_port = htons(static_cast<u_short>(port));

        if (bind(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR)
        {
            closesocket(sock);
            return false;
        }

        {
            std::lock_guard lock{m_socket_mutex};
            m_socket = FromSocket(sock);
            m_bound_port = static_cast<uint16_t>(port);
        }

        m_role = Role::Server;
        m_local_id.store(static_cast<uint32_t>(std::hash<std::string>{}("HNCoop-Server-" + std::to_string(port))));
        m_running.store(true);

        m_recv_thread = std::thread([this]() { RecvLoop(); });

        return true;
    }

    bool NetTransport::StartClient(std::string_view host, int port)
    {
        Stop();

        if (!EnsureWinsock())
        {
            return false;
        }

        SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (sock == INVALID_SOCKET)
        {
            return false;
        }

        DWORD timeout_ms = 200;
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));

        // Binding to an ephemeral port is what lets the server's replies come
        // back to us: without a bind they would have no return address.
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = INADDR_ANY;
        local.sin_port = 0;
        if (bind(sock, reinterpret_cast<sockaddr*>(&local), sizeof(local)) == SOCKET_ERROR)
        {
            closesocket(sock);
            return false;
        }

        {
            std::lock_guard lock{m_socket_mutex};
            m_socket = FromSocket(sock);
            m_bound_port = 0;
        }

        m_server_ip.assign(host);
        m_server_port = static_cast<uint16_t>(port);
        m_role = Role::Client;
        m_local_id.store(static_cast<uint32_t>(std::hash<std::string>{}("HNCoop-Client-" + m_server_ip + ":" + std::to_string(port))));
        m_running.store(true);

        m_recv_thread = std::thread([this]() { RecvLoop(); });

        return true;
    }

    void NetTransport::Stop()
    {
        m_running.store(false);

        if (m_recv_thread.joinable())
        {
            m_recv_thread.join();
        }

        std::lock_guard lock{m_socket_mutex};
        if (m_socket != static_cast<uintptr_t>(~0))
        {
            closesocket(ToSocket(m_socket));
            m_socket = static_cast<uintptr_t>(~0);
        }

        m_role = Role::None;
        m_bound_port = 0;
        m_server_ip.clear();
        m_server_port = 0;

        std::lock_guard peer_lock{m_peer_mutex};
        m_peers.clear();
    }

    // ------------------------------------------------------------------
    // Receive thread
    // ------------------------------------------------------------------

    void NetTransport::RecvLoop()
    {
        uint8_t buffer[1500]{};

        while (m_running.load())
        {
            SOCKET sock = INVALID_SOCKET;
            {
                std::lock_guard lock{m_socket_mutex};
                sock = ToSocket(m_socket);
            }

            if (sock == INVALID_SOCKET)
            {
                break;
            }

            sockaddr_in from{};
            int from_len = sizeof(from);
            const int received = recvfrom(sock,
                                           reinterpret_cast<char*>(buffer),
                                           static_cast<int>(sizeof(buffer)),
                                           0,
                                           reinterpret_cast<sockaddr*>(&from),
                                           &from_len);

            if (received == SOCKET_ERROR)
            {
                // SO_RCVTIMEO returns WSAETIMEDOUT while idle; that is the
                // normal wake-up path, not an error worth logging every time.
                continue;
            }

            if (received <= 0)
            {
                continue;
            }

            NetPacket packet{};
            if (!NetCodec::Decode(buffer, static_cast<size_t>(received), packet))
            {
                continue;
            }

            // Ignore our own echoed packets (possible with a loopback peer).
            if (packet.SenderId == m_local_id.load())
            {
                continue;
            }

            // Drop datagrams that were delivered twice or arrived out of order.
            // Applying a toggle twice would flip a door open and straight back.
            if (IsDuplicate(packet))
            {
                continue;
            }

            char ip_text[INET_ADDRSTRLEN]{};
            inet_ntop(AF_INET, &from.sin_addr, ip_text, sizeof(ip_text));
            const uint16_t from_port = ntohs(from.sin_port);

            // In server role, remember whoever talked to us so broadcasts can
            // reach them.
            if (m_role == Role::Server)
            {
                TouchPeer(ip_text, from_port);
            }

            {
                std::lock_guard lock{m_inbound_mutex};
                m_inbound.push_back(std::move(packet));

                // Never let a stalled consumer grow the queue without bound.
                constexpr size_t MaxQueued = 256;
                if (m_inbound.size() > MaxQueued)
                {
                    m_inbound.pop_front();
                }
            }
        }
    }

    void NetTransport::TouchPeer(const std::string& ip, uint16_t port)
    {
        const std::string key = ip + ":" + std::to_string(port);

        std::lock_guard lock{m_peer_mutex};
        for (const std::string& peer : m_peers)
        {
            if (peer == key)
            {
                return;
            }
        }

        m_peers.push_back(key);
    }

    void NetTransport::AssignSequence(NetPacket& packet)
    {
        // Monotonic per sender; wraps naturally on uint32_t.
        packet.Sequence = m_send_sequence.fetch_add(1, std::memory_order_relaxed);
    }

    bool NetTransport::IsDuplicate(const NetPacket& packet)
    {
        // Handshakes and heartbeats are inherently repeatable, so they are never
        // treated as duplicates.
        if (packet.Type == NetPacketType::Handshake || packet.Type == NetPacketType::Heartbeat)
        {
            return false;
        }

        std::lock_guard lock{m_dedup_mutex};

        for (auto& [sender_id, last_sequence] : m_last_sequence)
        {
            if (sender_id != packet.SenderId)
            {
                continue;
            }

            // A datagram re-ordered behind a newer one, or an exact repeat, is a
            // duplicate. UDP is unordered, so "<= last" (not just "==") is the
            // correct test for the state-sync packets this mod sends.
            if (packet.Sequence <= last_sequence)
            {
                return true;
            }

            last_sequence = packet.Sequence;
            return false;
        }

        // First packet from this sender: remember it and accept.
        m_last_sequence.emplace_back(packet.SenderId, packet.Sequence);
        return false;
    }

    // ------------------------------------------------------------------
    // Sending
    // ------------------------------------------------------------------

    bool NetTransport::SendToPeer(const NetPacket& packet, const std::string& ip, uint16_t port)
    {
        if (!m_running.load())
        {
            return false;
        }

        // Stamp the sequence number here so every datagram carries a fresh one,
        // even when one Send() fans the same packet out to several peers.
        NetPacket stamped = packet;
        AssignSequence(stamped);

        std::vector<uint8_t> bytes{};
        if (!NetCodec::Encode(stamped, bytes))
        {
            return false;
        }

        SOCKET sock = INVALID_SOCKET;
        {
            std::lock_guard lock{m_socket_mutex};
            sock = ToSocket(m_socket);
        }
        if (sock == INVALID_SOCKET)
        {
            return false;
        }

        sockaddr_in target{};
        target.sin_family = AF_INET;
        target.sin_port = htons(static_cast<u_short>(port));
        if (inet_pton(AF_INET, ip.c_str(), &target.sin_addr) != 1)
        {
            return false;
        }

        const int sent = sendto(sock,
                                 reinterpret_cast<const char*>(bytes.data()),
                                 static_cast<int>(bytes.size()),
                                 0,
                                 reinterpret_cast<sockaddr*>(&target),
                                 sizeof(target));

        return sent == static_cast<int>(bytes.size());
    }

    bool NetTransport::Send(const NetPacket& packet)
    {
        if (!m_running.load())
        {
            return false;
        }

        if (m_role == Role::Client)
        {
            // Client: the packet goes to the single configured server.
            return SendToPeer(packet, m_server_ip, m_server_port);
        }

        if (m_role == Role::Server)
        {
            // Server: broadcast to every peer that has checked in.
            std::vector<std::string> peers{};
            {
                std::lock_guard lock{m_peer_mutex};
                peers = m_peers;
            }

            bool any = false;
            for (const std::string& peer : peers)
            {
                std::string ip{};
                uint16_t port = 0;
                SplitPeer(peer, ip, port);
                if (port != 0 && SendToPeer(packet, ip, port))
                {
                    any = true;
                }
            }
            return any;
        }

        return false;
    }

    // ------------------------------------------------------------------
    // Game-thread side
    // ------------------------------------------------------------------

    bool NetTransport::PopInbound(NetPacket& out_packet)
    {
        std::lock_guard lock{m_inbound_mutex};
        if (m_inbound.empty())
        {
            return false;
        }

        out_packet = std::move(m_inbound.front());
        m_inbound.pop_front();
        return true;
    }

    std::vector<std::string> NetTransport::GetPeerList() const
    {
        std::lock_guard lock{m_peer_mutex};
        return m_peers;
    }

    size_t NetTransport::PeerCount() const
    {
        std::lock_guard lock{m_peer_mutex};
        return m_peers.size();
    }
} // namespace HNCoop
