// HNCoop - Listen Server / Client session management for Hello Neighbor 1.
//
// Responsibilities:
//   1. Start a listen server        -> "open <Map>?listen?Port=<n>" + bind the
//                                      co-op UDP side-channel (see NetTransport)
//   2. Connect a second player      -> "open <ip>:<port>" + point the side-channel
//                                      at the same host
//   3. React to a joining player    -> PostLogin hook, spawn the second pawn and
//                                      enable replication on it
//
// Everything the mod needs from the engine is reached through the same console
// commands the game itself uses ("open", "disconnect"), because Hello
// Neighbor 1 has no exposed C++ link-time API for multiplayer startup - the
// engine's exec functions are the supported entry point and are exactly what a
// mod kit or a Lua script would call.
//
// The interaction side-channel (port 7778 by default, i.e. the engine port + 1)
// lives in NetTransport and is started/stopped here, in lockstep with the
// engine session's own lifecycle.

#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <string_view>

#include "CoopCommon.h"

namespace HNCoop
{
    // Result of a session action, so the caller (keybind / UI) can report it.
    enum class CoopResult
    {
        Ok,
        AlreadyInRole,
        NotInGameWorld,
        EngineCallFailed,
    };

    class MultiplayerManager
    {
      public:
        static MultiplayerManager& Get();

        // Installs the engine hooks the manager relies on. Called once after
        // UE4SS has initialised the Unreal module (on_unreal_init).
        void Initialize();
        void Shutdown();

        // ------------------------------------------------------------------
        // Session control
        // ------------------------------------------------------------------

        // Host: loads the current map as a listen server on `port`.
        // `map_name` may be empty to reuse the map currently loaded.
        CoopResult StartListenServer(int port = CoopDefaultPort, std::string_view map_name = {});

        // Client/joiner: connects to an existing listen server.
        CoopResult ConnectToHost(std::string_view host, int port = CoopDefaultPort);

        // ---------------------------------------------------------------
        // ip.txt support (for Radmin VPN / LAN).
        //
        // The host address lives in a plain "ip.txt" next to the mod DLL or in
        // the game root, so a player can type an address without a settings UI.
        // The file may contain just the address ("192.168.1.50"), or an
        // address and a port ("192.168.1.50:7778"), one entry per line; the
        // first non-empty, non-comment line wins.
        // ---------------------------------------------------------------
        struct HostAddress
        {
            std::string Host{"127.0.0.1"};
            int Port{CoopDefaultPort};
        };

        // Reads ip.txt from the mod folder (or the game root). Returns the
        // parsed address and sets out_created when the template file had to be
        // written because none existed. Falls back to 127.0.0.1:7777.
        HostAddress ReadHostAddress(bool& out_created) const;

        // Parses the text of an ip.txt file. Exposed separately so the format
        // can be unit-tested without touching the filesystem.
        static HostAddress ParseHostAddress(std::string_view text);

        // Convenience: reads ip.txt and connects to whatever it says. This is
        // what the F10 key bind calls.
        CoopResult ConnectFromIpFile();

        // Both: returns the session to single-player.
        void Disconnect();

        // ------------------------------------------------------------------
        // Role queries. These read the engine's own state, never our own
        // bookkeeping, so they stay correct across map travels.
        // ------------------------------------------------------------------
        bool IsListenServer();
        bool IsClient();
        bool IsSinglePlayer();

        // The player controller the mod is running as locally.
        Unreal::UObject* GetLocalPlayerController();

        // ---------------------------------------------------------------
        // PostLogin handling. Public so the hook callback (installed in
        // ObjectSync/dllmain) can route into it.
        // ---------------------------------------------------------------

        // Called on the server when a new player has logged in. Spawns /
        // re-uses a pawn for that controller and turns replication on.
        void HandlePostLogin(Unreal::UObject* new_player);

        // Enables bReplicates / bReplicateMovement on a pawn so the server
        // and the other client see it move.
        bool EnableReplicationForPawn(Unreal::UObject* pawn);

      private:
        MultiplayerManager() = default;

        // Runs an engine console command through the local player controller,
        // the same path a console keystroke takes.
        bool ExecuteConsoleCommand(std::string_view command);

        // The last known join was already handled (guards double PostLogin).
        std::mutex m_state_mutex{};
        std::atomic_bool m_initialized{false};

        // Cached class handles, resolved once on first use.
        Unreal::UClass* m_game_mode_class{};
        Unreal::UClass* m_player_controller_class{};
    };
} // namespace HNCoop
