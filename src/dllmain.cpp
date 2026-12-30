// HNCoop - UE4SS C++ mod entry point for Hello Neighbor 1 co-op.
//
// UE4SS loads <Mods>/HNCoop/dlls/*.dll and resolves two exports:
//   RC::CppUserModBase* start_mod()
//   void uninstall_mod(RC::CppUserModBase*)
//
// Lifecycle, in the order UE4SS calls it:
//   constructor            - set metadata, register key binds
//   on_unreal_init()       - the Unreal module is ready: install hooks
//   on_update()            - periodic tick
//   destructor             - remove hooks, join the UDP thread
//
// Hook API notes (verified against the UE4SS checkout):
//   * RC::Unreal::Hook::RegisterProcessEventPreCallback(callback, FCallbackOptions)
//     with callback signature (TCallbackIterationData&, UObject*, UFunction*, void*)
//   * RC::Unreal::Hook::RegisterEngineTickPreCallback(callback, FCallbackOptions)
//     with callback signature (TCallbackIterationData<void>&, UEngine*, float, bool)
//   * RC::Unreal::Hook::UnregisterCallback(id)
//   * FCallbackOptions{permanent, hook_into_engine_callback, mod_name, callback_name}
//
// Threading note: the ProcessEvent hook and the engine tick both run on the
// game thread. The UDP receive thread lives in NetTransport and only ever
// touches plain data; ObjectSync::Tick (driven from the engine tick below) is
// the point where packets become UObject operations.

#include <string>

#include <Mod/CppUserModBase.hpp>
#include <UE4SSProgram.hpp>

#include <Unreal/Hooks/Hooks.hpp>
#include <Unreal/UEngine.hpp>

#include <Input/KeyDef.hpp>

#include "MultiplayerManager.h"
#include "NeighborSync.h"
#include "NetTransport.h"
#include "ObjectSync.h"

using namespace RC;

namespace
{
    // Key bindings for the session controls. These are the same values the
    // game leaves free in a co-op session; they only trigger while the mod is
    // loaded and the game window has focus.
    constexpr auto ListenServerKey = RC::Input::Key::F9;
    constexpr auto ConnectKey = RC::Input::Key::F10;
    constexpr auto DisconnectKey = RC::Input::Key::F11;
} // namespace

class HNCoopMod : public RC::CppUserModBase
{
  public:
    HNCoopMod() : CppUserModBase()
    {
        ModName = STR("HNCoop");
        ModVersion = STR("0.2.0");
        ModDescription = STR("Co-operative multiplayer for Hello Neighbor 1 (listen server + client)");
        ModAuthors = STR("HNCoop");

        // Session controls are driven by key binds rather than console
        // commands so they work without opening the console.
        register_keydown_event(ListenServerKey, []() {
            HNCoop::MultiplayerManager::Get().StartListenServer();
        });

        register_keydown_event(ConnectKey, []() {
            // F10 reads the host address from ip.txt (next to the game exe).
            // If the file is missing a template is written with 127.0.0.1, so
            // the two-instances-on-one-PC setup works out of the box and a
            // Radmin VPN / LAN player only has to edit one line.
            HNCoop::MultiplayerManager::Get().ConnectFromIpFile();
        });

        register_keydown_event(DisconnectKey, []() {
            HNCoop::MultiplayerManager::Get().Disconnect();
        });
    }

    ~HNCoopMod() override
    {
        if (m_process_event_hook != Unreal::Hook::ERROR_ID)
        {
            Unreal::Hook::UnregisterCallback(m_process_event_hook);
            m_process_event_hook = Unreal::Hook::ERROR_ID;
        }

        if (m_tick_hook != Unreal::Hook::ERROR_ID)
        {
            Unreal::Hook::UnregisterCallback(m_tick_hook);
            m_tick_hook = Unreal::Hook::ERROR_ID;
        }

        HNCoop::NeighborSync::Get().Shutdown();
        HNCoop::ObjectSync::Get().Shutdown();
        HNCoop::MultiplayerManager::Get().Shutdown();

        // MultiplayerManager::Shutdown stops the transport, but call it here
        // again defensively: the receive thread must be joined before this DLL
        // is unloaded, or it would run code from unmapped memory.
        HNCoop::NetTransport::Get().Stop();
    }

    // Called once the Unreal module is initialised; before this, nothing in
    // the Unreal namespace may be touched.
    auto on_unreal_init() -> void override
    {
        HNCoop::LogInfo("HNCoop starting");

        HNCoop::MultiplayerManager::Get().Initialize();
        HNCoop::ObjectSync::Get().Initialize();
        HNCoop::NeighborSync::Get().Initialize();

        // ProcessEvent pre-hook: lets ObjectSync see every UFUNCTION call and
        // pick out the interaction entry points, and lets NeighborSync notice
        // when the Neighbor's target is reset.
        Unreal::Hook::FCallbackOptions options{false, true, STR("HNCoop"), STR("InteractionHook")};
        m_process_event_hook = Unreal::Hook::RegisterProcessEventPreCallback(
                [](Unreal::Hook::TCallbackIterationData<void>&, Unreal::UObject* context, Unreal::UFunction* function, void*) -> void {
                    HNCoop::ObjectSync::Get().OnProcessEvent(context, function);
                    HNCoop::NeighborSync::Get().OnProcessEvent(context, function);
                },
                options);

        if (m_process_event_hook == Unreal::Hook::ERROR_ID)
        {
            HNCoop::LogError("Failed to install the ProcessEvent hook; interactions will not sync");
        }

        // Engine tick: drains the outbound interaction queue, keeps the
        // session state fresh, and drives the server-side AI targeting and the
        // periodic StateSync timer.
        m_tick_hook = Unreal::Hook::RegisterEngineTickPreCallback(
                [](Unreal::Hook::TCallbackIterationData<void>&, Unreal::UEngine*, float delta_time, bool) -> void {
                    HNCoop::ObjectSync::Get().Tick(delta_time);
                    HNCoop::NeighborSync::Get().Tick(delta_time);
                },
                options);

        if (m_tick_hook == Unreal::Hook::ERROR_ID)
        {
            HNCoop::LogWarn("Failed to install the engine tick hook; queued interactions will not drain");
        }
    }

    auto on_update() -> void override
    {
    }

  private:
    Unreal::Hook::GlobalCallbackId m_process_event_hook{Unreal::Hook::ERROR_ID};
    Unreal::Hook::GlobalCallbackId m_tick_hook{Unreal::Hook::ERROR_ID};
};

extern "C"
{
    __declspec(dllexport) RC::CppUserModBase* start_mod()
    {
        return new HNCoopMod();
    }

    __declspec(dllexport) void uninstall_mod(RC::CppUserModBase* mod)
    {
        delete mod;
    }
}
