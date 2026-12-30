// HNCoop - interaction synchronisation for Hello Neighbor 1 co-op.
//
// Scope: intercept the interactions a co-op session has to keep in sync and
// relay them over the UDP side-channel (NetTransport):
//
//   * doors  (ADoor / AFlat style actors: the interactable "use" verb)
//   * locks  (key-based unlocks on those doors)
//   * items  (picking an item up into an inventory slot / dropping it again)
//
// Hello Neighbor 1 does not replicate any of these by default: the player
// blueprint drives them locally through BlueprintCallable UFUNCTIONs, so a
// second player sees doors that never open and items that never move.
//
// Data flow
// ---------
//   client  : ProcessEvent -> BuildEvent -> NetTransport::Send (to server)
//   server  : NetTransport::PopInbound -> ApplyInteraction (authoritative)
//             -> NetTransport::Send (broadcast to every client)
//   client  : NetTransport::PopInbound -> ApplyInteraction (mirror state)
//
// Nothing here touches a UObject from the network thread: the receive thread
// only fills NetTransport's queue, and this class drains that queue on the game
// thread from its Tick(), which runs inside UE4SS' EngineTick hook.

#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "CoopCommon.h"

namespace HNCoop
{
    // What kind of interaction happened.
    enum class InteractionKind
    {
        DoorToggle,   // a door opened/closed
        DoorLock,     // a door was locked/unlocked with a key
        ItemPickup,   // an item was picked up (into an inventory slot)
        ItemDrop,     // an item was dropped back into the world
    };

    // One interaction, as relayed between peers.
    struct InteractionEvent
    {
        InteractionKind Kind{};

        // Identity of the interactable actor. Three independent keys are carried
        // so the receiver can still find the actor when the two peers name their
        // instances differently (e.g. "Door_3" vs "Door_C_3"):
        //   * ActorName  - GetName() at the sender
        //   * ActorHash  - FNV-1a of that name
        //   * Location   - world position at the sender
        std::string ActorName{};
        uint32_t ActorHash{};
        float LocationX{};
        float LocationY{};
        float LocationZ{};

        // Whether the interaction ended in the "active" state (door open,
        // door locked, item held).
        bool bActive{};

        // Inventory slot index for ItemPickup, -1 otherwise.
        int SlotIndex{-1};

        // Full state bitmask for StateSync packets (see StateFlag* in
        // NetTransport.h). Zero for ordinary interactions.
        uint8_t StateFlags{};
    };

    class ObjectSync
    {
      public:
        static ObjectSync& Get();

        // Installs the ProcessEvent hook and resolves the interaction function
        // names. Called once from on_unreal_init.
        void Initialize();
        void Shutdown();

        // ------------------------------------------------------------------
        // Hook entry point. The ProcessEvent pre-callback forwards here.
        // Returns true when the call was an interaction we recognised.
        // ------------------------------------------------------------------
        bool OnProcessEvent(Unreal::UObject* context, Unreal::UFunction* function);

        // ------------------------------------------------------------------
        // Applying an interaction. Runs on the game thread only.
        // ------------------------------------------------------------------
        void ApplyInteraction(const InteractionEvent& event);

        // Applies an authoritative state snapshot (StateSync) to an actor.
        // Unlike ApplyInteraction this is a *correction*: if the actor already
        // has that state nothing is written, so the door does not replay its
        // open animation or sound just because the client was already in sync.
        void ApplyStateSync(const InteractionEvent& event);

        // ------------------------------------------------------------------
        // Outbound queue. Interactions performed locally that still need to be
        // relayed. Drained by the manager's tick.
        // ------------------------------------------------------------------
        bool PopEvent(InteractionEvent& out_event);

        // Drains both the outbound queue (as the sender) and the transport's
        // inbound queue (as the receiver), and drives the periodic StateSync
        // timer. Called every engine tick, on the game thread.
        void Tick(float delta_time);

        // True when the local player performed the interaction and should send
        // it (client -> server direction).
        bool IsLocalAuthorityFor(Unreal::UObject* actor) const;

        // ------------------------------------------------------------------
        // Periodic state reconciliation (server -> all clients).
        //
        // UDP can lose a datagram. An interaction that never arrived would leave
        // a door open on the server and closed on the client forever, so the
        // server periodically re-sends the current state of every interactive
        // actor near a player. The client applies it as a silent correction
        // (ApplyStateSync), never as a fresh interaction.
        // ------------------------------------------------------------------
        void MaybeSendPeriodicSync(float delta_time);

        // Sends one StateSync packet per interactive actor found around the
        // players. Exposed for the tick timer and for a manual resync request.
        void BroadcastStateSnapshot();

        // ------------------------------------------------------------------
        // Catch handling (item 5 of stage 3).
        //
        // When the Neighbor catches a player, Hello Neighbor 1 restarts the
        // level. In a co-op session that would reset every door and throw the
        // other player out, so instead we block the reload and respawn only the
        // caught character at a PlayerStart, then sync its position.
        // ------------------------------------------------------------------
        void HandlePlayerCaught(Unreal::UObject* caught_actor);

        // Teleports `actor` to a PlayerStart (or the level's spawn point when
        // none exists). Server side only.
        bool RespawnActorAtPlayerStart(Unreal::UObject* actor);

        // True when the local session is a live multiplayer session and full
        // level restarts must therefore be suppressed.
        bool ShouldBlockLevelRestart() const;

      private:
        ObjectSync() = default;

        // Classifies a UFunction name into an InteractionKind.
        // Returns false when the function is not an interaction.
        static bool ClassifyFunction(const Unreal::UFunction* function, InteractionKind& out_kind);

        // Builds the event from the intercepted call context.
        bool BuildEvent(Unreal::UObject* context, Unreal::UFunction* function,
                        InteractionKind kind, InteractionEvent& out_event);

        // Resolves the actor an incoming event refers to: by name, then by
        // hash, then by nearest-actor-of-matching-class using the location.
        Unreal::UObject* ResolveActor(const InteractionEvent& event);

        // Resolves an actor by its plain object name (GetName) via a full scan.
        Unreal::UObject* ResolveActorByName(const std::string& name);

        // Nearest actor whose name hashes to `hash` AND whose class matches the
        // kind's expected class, within a radius of the carried location.
        Unreal::UObject* ResolveActorByProximity(const InteractionEvent& event);

        // Server side: applies an event and broadcasts the authoritative state
        // to every connected client.
        void ApplyAndBroadcast(const InteractionEvent& event);

        // Reads an actor's current interactive state into `event` (kind + flags).
        // Returns false when the actor exposes none of the known state flags.
        bool ReadActorState(Unreal::UObject* actor, InteractionEvent& out_event);

        std::mutex m_queue_mutex{};
        std::vector<InteractionEvent> m_outbound{};
        std::atomic_bool m_initialized{false};

        // Time accumulator for the periodic StateSync broadcast.
        float m_sync_timer{0.0f};

        // Cached interaction function names, resolved on first use.
        std::vector<std::string> m_door_functions{};
        std::vector<std::string> m_lock_functions{};
        std::vector<std::string> m_pickup_functions{};
        std::vector<std::string> m_drop_functions{};
    };
} // namespace HNCoop
