// HNCoop - Listen Server / Client session management implementation.
//
// Two engine access patterns are used here, both verified against UE4SS' own
// sources in ./include/UE4SS:
//
//  1. Console commands (listen/join/travel) go through
//     UObject::ProcessConsoleExec, the same reflection call UE4SS exposes to
//     Lua as "ProcessConsoleExec" (see LuaType/LuaUObject.hpp).
//
//  2. UFUNCTION calls (RestartPlayer, SetReplicates, SetReplicateMovement) go
//     through UObject::ProcessEvent with a parameter struct, the same way
//     UE4SS calls IsPlayerControlled in src/GUI/LiveView.cpp.
//
// UFUNCTIONs are resolved by their "/Script/Engine.Class:Function" path, which
// is the form UE4SS uses for StaticFindObject lookups of functions, with a
// name-based fallback off the object's class for game-specific functions.

#include "MultiplayerManager.h"

#include "IpFileParser.h"
#include "NetTransport.h"

#include <string>
#include <string_view>
#include <vector>

#include <filesystem>
#include <fstream>
#include <sstream>

#include <Unreal/FOutputDevice.hpp>
#include <Unreal/Core/Containers/FString.hpp>
#include <Helpers/String.hpp>

namespace HNCoop
{
    namespace
    {
        // Widen an ASCII command into RC::CharType (wchar_t on Windows,
        // char16_t in a forced-u16 build).
        RC::StringType Widen(const std::string& ascii)
        {
            RC::StringType wide{};
            wide.reserve(ascii.size());
            for (char c : ascii)
            {
                wide.push_back(static_cast<RC::CharType>(static_cast<unsigned char>(c)));
            }
            return wide;
        }

        // ---------------------------------------------------------------
        // Console command execution.
        //
        // UObject::ProcessConsoleExec(Command, OutputDevice, Executor) is what
        // a console keystroke calls. The executor is the object that decides
        // how to route the command - for "open" that is the local player
        // controller, so commands behave exactly as if typed in the console.
        // ---------------------------------------------------------------
        bool RunConsoleCommand(Unreal::UObject* executor, const std::string& command)
        {
            if (!executor)
            {
                return false;
            }

            const RC::StringType wide_command = Widen(command);
            Unreal::FOutputDevice output{};
            return executor->ProcessConsoleExec(wide_command.c_str(), output, executor);
        }

        // Resolves a UFunction by its fully qualified engine path first
        // ("/Script/Engine.Actor:SetReplicates"), then falls back to a lookup
        // by name on the object's own class for game-specific functions.
        Unreal::UFunction* ResolveFunction(Unreal::UObject* object, const char* full_path, const char* short_name)
        {
            if (Unreal::UFunction* by_path =
                        Unreal::UObjectGlobals::StaticFindObject<Unreal::UFunction*>(nullptr, nullptr, Widen(full_path).c_str()))
            {
                return by_path;
            }

            return FindFunctionByName(object, short_name);
        }

        // Calls a UFUNCTION whose only parameter is a bool, and which has no
        // return value. Used for SetReplicates / SetReplicateMovement.
        bool CallVoidBoolFunction(Unreal::UObject* object, const char* full_path, const char* short_name, bool value)
        {
            Unreal::UFunction* function = ResolveFunction(object, full_path, short_name);
            if (!function)
            {
                return false;
            }

            struct BoolParam
            {
                bool Value{};
            } params{value};

            object->ProcessEvent(function, &params);
            return true;
        }
    } // namespace

    MultiplayerManager& MultiplayerManager::Get()
    {
        static MultiplayerManager instance{};
        return instance;
    }

    // ------------------------------------------------------------------
    // ip.txt
    // ------------------------------------------------------------------

    MultiplayerManager::HostAddress MultiplayerManager::ParseHostAddress(std::string_view text)
    {
        // The parsing rules live in IpFileParser.h so they can be unit-tested
        // without linking UE4SS; this is a thin adaptation to the member type.
        const ::HNCoop::HostAddress parsed = IpFileParser::Parse(text);
        return HostAddress{parsed.Host, parsed.Port};
    }

    MultiplayerManager::HostAddress MultiplayerManager::ReadHostAddress(bool& out_created) const
    {
        out_created = false;

        namespace fs = std::filesystem;

        // Candidate locations, most specific first:
        //   1. the game executable directory -- <Game>/Binaries/Win64, i.e. next
        //      to HelloNeighbor-Win64-Shipping.exe. This is what
        //      UE4SSProgram::get_game_executable_directory() returns (it is the
        //      GetModuleHandle(nullptr) exe's parent directory).
        //   2. the UE4SS root directory -- where UE4SS.dll lives.
        //   3. the UE4SS working directory.
        //
        // The mod's own DLL directory is NOT reachable from here: the plugin is
        // loaded by UE4SS from <Mods>/HNCoop/dlls/main.dll and UE4SS exposes
        // only its own module path, not the loaded mod's.
        std::vector<fs::path> candidates{};
        try
        {
            const fs::path exe_dir = RC::UE4SSProgram::get_program().get_game_executable_directory();
            candidates.push_back(exe_dir / "ip.txt");
        }
        catch (...)
        {
            // The program object is not available before Unreal init; ignore.
        }

        try
        {
            const fs::path module_path = RC::UE4SSProgram::get_program().get_module_directory();
            const fs::path module_dir = fs::path(module_path).parent_path();
            if (!module_dir.empty())
            {
                candidates.push_back(module_dir / "ip.txt");
            }
        }
        catch (...)
        {
        }

        try
        {
            const fs::path working_dir = RC::UE4SSProgram::get_program().get_working_directory();
            if (!working_dir.empty())
            {
                candidates.push_back(fs::path(working_dir) / "ip.txt");
            }
        }
        catch (...)
        {
        }

        for (const fs::path& path : candidates)
        {
            std::error_code ec{};
            if (fs::exists(path, ec))
            {
                std::ifstream file(path);
                if (file)
                {
                    std::stringstream buffer{};
                    buffer << file.rdbuf();
                    const HostAddress parsed = ParseHostAddress(buffer.str());
                    LogInfo("ip.txt (" + path.string() + "): using " + parsed.Host + ":" +
                            std::to_string(parsed.Port));
                    return parsed;
                }
            }
        }

        // No ip.txt anywhere: create a template so the user has something to
        // edit, and connect to loopback.
        if (!candidates.empty())
        {
            const fs::path template_path = candidates.front();
            std::error_code ec{};
            std::ofstream out(template_path, std::ios::trunc);
            if (out)
            {
                out << "# HNCoop: address of the listen-server host.\n"
                       "# Examples:  192.168.1.50    or   192.168.1.50:7777\n"
                       "127.0.0.1\n";
                out_created = true;
                LogInfo("ip.txt not found; created a template at the game root");
            }
        }

        return HostAddress{};
    }

    void MultiplayerManager::Initialize()
    {
        if (m_initialized.exchange(true))
        {
            return;
        }

        m_game_mode_class = FindClass(GameModeClassPath);
        m_player_controller_class = FindClass(PlayerControllerClassPath);

        // Bail out loudly if the engine classes did not resolve: every other
        // feature depends on them.
        if (!m_game_mode_class || !m_player_controller_class)
        {
            LogError("Engine classes did not resolve; co-op features are disabled");
            m_initialized.store(false);
            return;
        }

        LogInfo("MultiplayerManager initialised");
    }

    void MultiplayerManager::Shutdown()
    {
        m_initialized.store(false);
        m_game_mode_class = nullptr;
        m_player_controller_class = nullptr;

        // The transport owns a background thread and a socket, so it must be
        // joined before the mod DLL is unloaded.
        NetTransport::Get().Stop();
    }

    // ------------------------------------------------------------------
    // Role queries
    // ------------------------------------------------------------------

    Unreal::UObject* MultiplayerManager::GetLocalPlayerController()
    {
        // There is exactly one local PlayerController; FindFirstOf walks the
        // object array and returns the first instance of the class.
        Unreal::UObject* controller = Unreal::UObjectGlobals::FindFirstOf(STR("PlayerController"));
        if (!controller)
        {
            return nullptr;
        }

        // bIsLocalPlayerController is the engine's own discriminator between
        // the local player's controller and a remote one.
        if (GetBoolProperty(controller, "bIsLocalPlayerController", false))
        {
            return controller;
        }

        return nullptr;
    }

    bool MultiplayerManager::IsListenServer()
    {
        Unreal::UObject* controller = GetLocalPlayerController();
        Unreal::UObject* world = controller ? controller->GetWorld() : nullptr;
        if (!world)
        {
            return false;
        }

        // ENetMode: 0 Standalone, 1 DedicatedServer, 2 ListenServer, 3 Client.
        return GetIntProperty(world, "NetMode", 0) == 2;
    }

    bool MultiplayerManager::IsClient()
    {
        Unreal::UObject* controller = GetLocalPlayerController();
        Unreal::UObject* world = controller ? controller->GetWorld() : nullptr;
        if (!world)
        {
            return false;
        }

        return GetIntProperty(world, "NetMode", 0) == 3;
    }

    bool MultiplayerManager::IsSinglePlayer()
    {
        return !IsListenServer() && !IsClient();
    }

    // ------------------------------------------------------------------
    // Session control
    // ------------------------------------------------------------------

    CoopResult MultiplayerManager::StartListenServer(int port, std::string_view map_name)
    {
        std::lock_guard lock{m_state_mutex};

        if (IsListenServer())
        {
            LogWarn("Already hosting a listen server");
            return CoopResult::AlreadyInRole;
        }

        std::string target{};
        if (map_name.empty())
        {
            // Reuse the currently loaded map. Its name comes from the world
            // object; we name-match against the object's own name rather than
            // a hard-coded map path so this works on any HN1 level.
            Unreal::UObject* controller = GetLocalPlayerController();
            Unreal::UObject* world = controller ? controller->GetWorld() : nullptr;
            if (!world)
            {
                LogError("No world loaded; cannot start a listen server");
                return CoopResult::NotInGameWorld;
            }

            const Unreal::FString world_name = world->GetName();
            target = to_utf8_string(world_name);
            if (target.empty())
            {
                LogError("Could not determine the current map name");
                return CoopResult::NotInGameWorld;
            }
        }
        else
        {
            target.assign(map_name);
        }

        // "<map>?listen?Port=<port>" is the engine's listen-server URL form.
        target.append("?listen?Port=");
        target.append(std::to_string(port));

        LogInfo("Starting listen server: " + target);
        if (!ExecuteConsoleCommand("open " + target))
        {
            return CoopResult::EngineCallFailed;
        }

        // Bring up the interaction side-channel on port+1. A failure here is
        // not fatal for the engine session, but interactions would then stay
        // local-only, so it is reported loudly.
        const int net_port = (port == CoopDefaultPort) ? CoopNetDefaultPort : port + 1;
        if (NetTransport::Get().StartServer(net_port))
        {
            LogInfo("Co-op UDP transport listening on port " + std::to_string(net_port));
        }
        else
        {
            LogError("Could not bind the co-op UDP port " + std::to_string(net_port) +
                     "; interactions will not be shared with other players");
        }

        return CoopResult::Ok;
    }


    CoopResult MultiplayerManager::ConnectFromIpFile()
    {
        bool created = false;
        const HostAddress address = ReadHostAddress(created);
        return ConnectToHost(address.Host, address.Port);
    }

    CoopResult MultiplayerManager::ConnectToHost(std::string_view host, int port)
    {
        std::lock_guard lock{m_state_mutex};

        if (IsClient())
        {
            LogWarn("Already connected to a host");
            return CoopResult::AlreadyInRole;
        }

        std::string target{host};
        target.append(":");
        target.append(std::to_string(port));

        LogInfo("Connecting to host: " + target);
        if (!ExecuteConsoleCommand("open " + target))
        {
            return CoopResult::EngineCallFailed;
        }

        // Point the UDP side-channel at the same host, on port+1.
        const int net_port = (port == CoopDefaultPort) ? CoopNetDefaultPort : port + 1;
        if (NetTransport::Get().StartClient(host, net_port))
        {
            LogInfo("Co-op UDP transport is sending to " + std::string(host) + ":" + std::to_string(net_port));

            // Announce ourselves so the server records our address and starts
            // broadcasting state to us. A UDP socket has no connection state,
            // so the server can only learn about a client from a packet.
            NetPacket hello{};
            hello.Type = NetPacketType::Handshake;
            hello.SenderId = NetTransport::Get().GetLocalId();
            NetTransport::Get().Send(hello);
        }
        else
        {
            LogError("Could not open the co-op UDP socket; interactions will stay local");
        }

        return CoopResult::Ok;
    }

    void MultiplayerManager::Disconnect()
    {
        std::lock_guard lock{m_state_mutex};

        // Tear the side-channel down first so no more events are sent while the
        // engine session is being torn down.
        NetTransport::Get().Stop();

        if (IsClient())
        {
            ExecuteConsoleCommand("disconnect");
        }
        else if (IsListenServer())
        {
            // Leaving a listen map returns the host to single-player.
            ExecuteConsoleCommand("disconnect");
        }
    }


    bool MultiplayerManager::ExecuteConsoleCommand(std::string_view command)
    {
        Unreal::UObject* controller = GetLocalPlayerController();
        if (!controller)
        {
            LogWarn("No local player controller; cannot run console command");
            return false;
        }

        return RunConsoleCommand(controller, std::string(command));
    }

    // ------------------------------------------------------------------
    // PostLogin / spawn
    // ------------------------------------------------------------------

    void MultiplayerManager::HandlePostLogin(Unreal::UObject* new_player)
    {
        if (!new_player)
        {
            return;
        }

        LogInfo("A player logged in; preparing their pawn");

        // Hello Neighbor 1 only spawns a pawn for the first player, so the
        // joining controller can arrive without one. RestartPlayer is the
        // engine's own spawn path and honours the GameMode's DefaultPawnClass
        // (which is the HN1 player blueprint), so we use it instead of
        // duplicating spawn logic.
        //
        // RestartPlayer lives on AGameModeBase and takes an AController*, so it
        // must be invoked on the game mode, not on the controller itself.
        if (Unreal::UObject* game_mode = Unreal::UObjectGlobals::FindFirstOf(STR("GameModeBase")))
        {
            if (Unreal::UFunction* restart_player =
                        ResolveFunction(game_mode, "/Script/Engine.GameModeBase:RestartPlayer", "RestartPlayer"))
            {
                struct RestartPlayerParams
                {
                    Unreal::UObject* NewPlayer{};
                } params{new_player};

                game_mode->ProcessEvent(restart_player, &params);
            }
            else
            {
                LogWarn("RestartPlayer not found on the game mode; the joining player may have no pawn");
            }
        }
        else
        {
            LogWarn("No game mode found; cannot spawn a pawn for the joining player");
        }

        // Turn replication on for whatever pawn the controller now owns. The
        // pawn is read back from the controller's "Pawn" object property.
        if (Unreal::UObject* pawn = GetObjectProperty(new_player, "Pawn"))
        {
            EnableReplicationForPawn(pawn);
        }
        else
        {
            LogWarn("Joining player still has no pawn after RestartPlayer");
        }
    }


    bool MultiplayerManager::EnableReplicationForPawn(Unreal::UObject* pawn)
    {
        if (!pawn)
        {
            return false;
        }

        // AActor::SetReplicates(bool) and AActor::SetReplicateMovement(bool) are
        // the two calls that make an actor replicate and interpolate its
        // movement across the network.
        const bool replicates = CallVoidBoolFunction(pawn, "/Script/Engine.Actor:SetReplicates", "SetReplicates", true);
        const bool movement = CallVoidBoolFunction(pawn, "/Script/Engine.Actor:SetReplicateMovement", "SetReplicateMovement", true);

        if (!replicates && !movement)
        {
            LogWarn("Could not enable replication on the pawn");
            return false;
        }

        return true;
    }
} // namespace HNCoop
