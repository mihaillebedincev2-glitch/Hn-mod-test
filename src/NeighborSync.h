// HNCoop - multiplayer adaptation of the Hello Neighbor 1 AI ("the Neighbor").
//
// Why the Neighbor needs adapting at all
// --------------------------------------
// Hello Neighbor 1's AI is built on the ShatalovBehavior task system (see
// ./reference/ShatalovBehavior/Source): an AActor/character ("ASosed" in the
// original, AHuman/the Neighbor in the shipped game) owns a
// UGameplayTasksComponent and a root UBehavior task tree. The tasks pick a
// target - normally "the player" - and chase it.
//
// That design assumes a single player: the target is effectively "the first
// player I can see", so with two players in the level the Neighbor reacts to
// only one of them (whichever the game happens to resolve first) and ignores
// the other. Nothing in the task tree is replicated either, because in
// single-player there was nothing to replicate.
//
// What this module does (server side only)
// ---------------------------------------
//   1. Finds the live Neighbor pawn and every player pawn in the level.
//   2. Every tick, scores the players by distance (with a visibility bias) and
//      picks the closest reachable one.
//   3. Writes that choice into the Neighbor's own target property
//      (Target / Player / ChaseTarget - whichever the build exposes), so the
//      existing task tree follows the new target with no changes to the game.
//   4. Makes sure the Neighbor actor has SetReplicates(true) and
//      SetReplicateMovement(true), so both clients see it move and animate.
//   5. Broadcasts the chosen target to clients (NeighborTarget packet), so a
//      client can keep its own copy of the AI state in sync.
//
// Everything here runs on the game thread (EngineTick / ProcessEvent only).

#pragma once

#include <atomic>
#include <string>
#include <vector>

#include "CoopCommon.h"

namespace HNCoop
{
    class NeighborSync
    {
      public:
        static NeighborSync& Get();

        // Resolves the actor class names this module works with. Called once
        // from on_unreal_init.
        void Initialize();
        void Shutdown();

        // Called every engine tick (game thread, inside the EngineTick hook).
        void Tick(float delta_time);

        // ------------------------------------------------------------------
        // Hook entry point: the Neighbor's own ProcessEvent traffic tells us
        // when its task tree is rebuilt or its target is cleared, which is the
        // moment to re-assert our target choice.
        // ------------------------------------------------------------------
        void OnProcessEvent(Unreal::UObject* context, Unreal::UFunction* function);

        // ------------------------------------------------------------------
        // The live Neighbor pawn (server or client), nullptr when absent.
        // ------------------------------------------------------------------
        Unreal::UObject* FindNeighbor() const;

        // All player pawns in the level (each APlayerController's Pawn).
        void CollectPlayerPawns(std::vector<Unreal::UObject*>& out_pawns) const;

        // ---------------------------------------------------------------
        // Target selection. Public so the behaviour can be unit-tested and
        // called from the UI/debug console.
        // ---------------------------------------------------------------

        // Picks the player the Neighbor should chase: the nearest one, biased
        // toward players it can see. Returns nullptr when no player is in range.
        Unreal::UObject* SelectChaseTarget(const std::vector<Unreal::UObject*>& player_pawns) const;

        // Writes `target` into the Neighbor's target property / target-setting
        // function. Returns true when one of the known properties existed.
        bool SetNeighborTarget(Unreal::UObject* neighbor, Unreal::UObject* target) const;

        // Reads back the Neighbor's current target (may be nullptr).
        Unreal::UObject* GetNeighborTarget(Unreal::UObject* neighbor) const;

        // Enables replication on the Neighbor actor.
        bool EnableNeighborReplication(Unreal::UObject* neighbor) const;

        // The last target this module chose (server side), or nullptr.
        Unreal::UObject* GetLastChosenTarget() const { return m_last_target; }

      private:
        NeighborSync() = default;

        // Moves the Neighbor toward a target by re-scoring on a timer rather
        // than every single frame (60 Hz target thrashing looks bad).
        void MaybeReselect(float delta_time);

        // Sends the chosen target to all clients.
        void BroadcastTarget(Unreal::UObject* target);

        std::atomic_bool m_initialized{false};

        // Timer for re-scoring the target.
        float m_reselect_timer{0.0f};

        // The target chosen most recently.
        Unreal::UObject* m_last_target{};
    };
} // namespace HNCoop
