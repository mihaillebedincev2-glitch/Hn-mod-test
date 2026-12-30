// HNCoop - multiplayer adaptation of the Hello Neighbor 1 AI ("the Neighbor").

#include "NeighborSync.h"

#include <cctype>
#include <string>
#include <string_view>
#include <vector>

#include <Helpers/String.hpp>

#include "MultiplayerManager.h"
#include "NetTransport.h"
#include "ObjectSync.h"

namespace HNCoop
{
    namespace
    {
        // ------------------------------------------------------------------
        // Helpers shared with the other modules' needs.
        // ------------------------------------------------------------------

        // Reads an actor's world position through its RootComponent, the same
        // way UE4SS' own actor dumper does.
        bool TryGetLocation(Unreal::UObject* actor, float& out_x, float& out_y, float& out_z)
        {
            if (!actor)
            {
                return false;
            }

            Unreal::UObject* root = GetObjectProperty(actor, "RootComponent");
            if (!root)
            {
                return false;
            }

            Unreal::FVector* location =
                    root->GetValuePtrByPropertyNameInChain<Unreal::FVector>(RC::FromCharTypePtr<TCHAR>(STR("RelativeLocation")));
            if (!location)
            {
                return false;
            }

            out_x = location->X();
            out_y = location->Y();
            out_z = location->Z();
            return true;
        }

        float DistSq(float ax, float ay, float az, float bx, float by, float bz)
        {
            const float dx = ax - bx;
            const float dy = ay - by;
            const float dz = az - bz;
            return dx * dx + dy * dy + dz * dz;
        }

        // True when a pawn is controlled by a player (rather than by the AI).
        // Goes through the engine's own UFUNCTION so it works for any Pawn.
        bool IsPlayerControlled(Unreal::UObject* pawn)
        {
            if (!pawn)
            {
                return false;
            }

            static Unreal::UFunction* function = Unreal::UObjectGlobals::StaticFindObject<Unreal::UFunction*>(
                    nullptr, nullptr, STR("/Script/Engine.Pawn:IsPlayerControlled"));
            if (!function)
            {
                return false;
            }

            struct Params
            {
                bool ReturnValue{};
            } params{};

            pawn->ProcessEvent(function, &params);
            return params.ReturnValue;
        }

        // True when the object's class derives from a class whose name contains
        // `fragment` (case-insensitive). Used to recognise the Neighbor without
        // hard-coding a single blueprint name.
        bool ClassNameContains(Unreal::UObject* object, std::string_view fragment)
        {
            if (!object)
            {
                return false;
            }

            Unreal::UStruct* as_struct = GetClassStruct(object);
            if (!as_struct)
            {
                return false;
            }

            std::string class_name = to_utf8_string(as_struct->GetName());
            for (char& c : class_name)
            {
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }

            std::string lowered{};
            lowered.reserve(fragment.size());
            for (char c : fragment)
            {
                lowered.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
            }

            return class_name.find(lowered) != std::string::npos;
        }

        // The property names a Hello Neighbor build may expose for "who the
        // Neighbor is chasing". Checked in order; the first one that resolves
        // and is an object property wins.
        constexpr const char* TargetPropertyCandidates[] = {
                "Target",
                "ChaseTarget",
                "TargetPlayer",
                "Player",
                "Enemy",
                "PlayerRef",
        };

        // The UFUNCTIONs a build may expose to change the target.
        constexpr const char* TargetFunctionCandidates[] = {
                "SetTarget",
                "SetChaseTarget",
                "SetPlayer",
                "OnPlayerChanged",
                "SetEnemy",
        };
    } // namespace

    NeighborSync& NeighborSync::Get()
    {
        static NeighborSync instance{};
        return instance;
    }

    void NeighborSync::Initialize()
    {
        if (m_initialized.exchange(true))
        {
            return;
        }

        LogInfo("NeighborSync initialised");
    }

    void NeighborSync::Shutdown()
    {
        m_initialized.store(false);
        m_last_target = nullptr;
        m_reselect_timer = 0.0f;
    }

    // ------------------------------------------------------------------
    // Discovery
    // ------------------------------------------------------------------

    Unreal::UObject* NeighborSync::FindNeighbor() const
    {
        // The Neighbor is an AI-controlled character. It is not a player pawn,
        // and its class name carries "Neighbor" in the shipped content (while
        // the mod-kit / reference build calls the same role "Sosed"). Both are
        // checked, then a fallback to "any non-player-controlled character".
        for (const char* literal : {"Neighbor", "Sosed"})
        {
            std::vector<Unreal::UObject*> candidates{};
            if (std::string(literal) == "Neighbor")
            {
                Unreal::UObjectGlobals::FindAllOf(STR("Neighbor"), candidates);
            }
            else
            {
                Unreal::UObjectGlobals::FindAllOf(STR("Sosed"), candidates);
            }

            for (Unreal::UObject* candidate : candidates)
            {
                if (candidate && !IsPlayerControlled(candidate))
                {
                    return candidate;
                }
            }
        }

        // Fallback: a Character that is not player-controlled AND whose class
        // name still looks like the Neighbor. Using the class-name test keeps us
        // from picking an unrelated NPC when the blueprint was renamed but kept
        // the role in its name.
        std::vector<Unreal::UObject*> characters{};
        Unreal::UObjectGlobals::FindAllOf(STR("Character"), characters);

        for (Unreal::UObject* candidate : characters)
        {
            if (candidate && !IsPlayerControlled(candidate) &&
                (ClassNameContains(candidate, "neighbor") || ClassNameContains(candidate, "sosed")))
            {
                return candidate;
            }
        }

        // Last resort: any non-player-controlled Character. This is what makes
        // the module still work if the project renamed the Neighbor class to
        // something with no recognisable word in it.
        for (Unreal::UObject* candidate : characters)
        {
            if (candidate && !IsPlayerControlled(candidate))
            {
                return candidate;
            }
        }

        return nullptr;
    }

    void NeighborSync::CollectPlayerPawns(std::vector<Unreal::UObject*>& out_pawns) const
    {
        // One pawn per PlayerController; that covers both the host and the
        // joining client without needing to walk the PlayerState array.
        std::vector<Unreal::UObject*> controllers{};
        Unreal::UObjectGlobals::FindAllOf(STR("PlayerController"), controllers);

        for (Unreal::UObject* controller : controllers)
        {
            if (!controller)
            {
                continue;
            }

            if (Unreal::UObject* pawn = GetObjectProperty(controller, "Pawn"))
            {
                out_pawns.push_back(pawn);
            }
        }
    }

    // ------------------------------------------------------------------
    // Target selection
    // ------------------------------------------------------------------

    Unreal::UObject* NeighborSync::SelectChaseTarget(const std::vector<Unreal::UObject*>& player_pawns) const
    {
        Unreal::UObject* neighbor = FindNeighbor();
        if (!neighbor || player_pawns.empty())
        {
            return nullptr;
        }

        float nx = 0, ny = 0, nz = 0;
        const bool have_neighbor_pos = TryGetLocation(neighbor, nx, ny, nz);

        // How far the Neighbor can notice a player. Generous enough to cover
        // an average HN1 room, small enough not to chase across the map.
        constexpr float NoticeRadius = 2500.0f;
        const float notice_radius_sq = NoticeRadius * NoticeRadius;

        Unreal::UObject* best = nullptr;
        float best_score = 0.0f;

        for (Unreal::UObject* pawn : player_pawns)
        {
            if (!pawn)
            {
                continue;
            }

            float px = 0, py = 0, pz = 0;
            if (!TryGetLocation(pawn, px, py, pz))
            {
                continue;
            }

            if (!have_neighbor_pos)
            {
                // Without a Neighbor position there is no distance to rank by,
                // so the first player pawn wins.
                return pawn;
            }

            const float dist_sq = DistSq(nx, ny, nz, px, py, pz);
            if (dist_sq > notice_radius_sq)
            {
                continue;
            }

            // Lower score == more attractive. A visible (line-of-sight) player
            // is preferred over a merely nearby one: the visibility bias is a
            // multiplicative reduction on the effective distance.
            float score = dist_sq;
            if (GetBoolProperty(pawn, "bIsVisible", false) || GetBoolProperty(pawn, "bWasRecentlyRendered", false))
            {
                score *= 0.5f;
            }

            if (best == nullptr || score < best_score)
            {
                best_score = score;
                best = pawn;
            }
        }

        return best;
    }

    Unreal::UObject* NeighborSync::GetNeighborTarget(Unreal::UObject* neighbor) const
    {
        if (!neighbor)
        {
            return nullptr;
        }

        for (const char* candidate : TargetPropertyCandidates)
        {
            if (Unreal::UObject* value = GetObjectProperty(neighbor, candidate))
            {
                return value;
            }
        }

        return nullptr;
    }

    bool NeighborSync::SetNeighborTarget(Unreal::UObject* neighbor, Unreal::UObject* target) const
    {
        if (!neighbor)
        {
            return false;
        }

        // Prefer an actual property write: the task tree reads the property.
        for (const char* candidate : TargetPropertyCandidates)
        {
            Unreal::FProperty* property = FindPropertyByName(neighbor, candidate);
            if (!property)
            {
                continue;
            }

            // Only write when this is really an object property; writing into
            // something else would corrupt the actor.
            if (Unreal::UObject* current = GetObjectProperty(neighbor, candidate))
            {
                if (current == target)
                {
                    return true; // already pointing at the right player
                }
            }

            // The property is an FObjectProperty: store the pointer directly.
            if (SetObjectProperty(neighbor, candidate, target))
            {
                return true;
            }
        }

        // Fall back to calling a setter UFUNCTION if the build exposes one.
        for (const char* candidate : TargetFunctionCandidates)
        {
            Unreal::UFunction* function = FindFunctionByName(neighbor, candidate);
            if (!function)
            {
                continue;
            }

            struct TargetParam
            {
                Unreal::UObject* Target{};
            } params{target};

            neighbor->ProcessEvent(function, &params);
            return true;
        }

        return false;
    }

    bool NeighborSync::EnableNeighborReplication(Unreal::UObject* neighbor) const
    {
        if (!neighbor)
        {
            return false;
        }

        // SetReplicates / SetReplicateMovement are the two calls that make the
        // Neighbor visible to both clients with smooth movement.
        struct BoolParam
        {
            bool Value{};
        };

        bool ok = false;

        if (Unreal::UFunction* set_replicates = FindFunctionByName(neighbor, "SetReplicates"))
        {
            BoolParam params{true};
            neighbor->ProcessEvent(set_replicates, &params);
            ok = true;
        }

        if (Unreal::UFunction* set_replicate_movement = FindFunctionByName(neighbor, "SetReplicateMovement"))
        {
            BoolParam params{true};
            neighbor->ProcessEvent(set_replicate_movement, &params);
            ok = true;
        }

        return ok;
    }

    // ------------------------------------------------------------------
    // Tick
    // ------------------------------------------------------------------

    void NeighborSync::MaybeReselect(float delta_time)
    {
        // Re-score at 4 Hz: the task tree reacts to a target change with its
        // own delay, so churning the target every frame only causes jitter.
        constexpr float ReselectIntervalSeconds = 0.25f;

        m_reselect_timer += delta_time > 0.0f ? delta_time : 0.0f;
        if (m_reselect_timer < ReselectIntervalSeconds)
        {
            return;
        }
        m_reselect_timer = 0.0f;

        Unreal::UObject* neighbor = FindNeighbor();
        if (!neighbor)
        {
            return;
        }

        // Replication must be on for the clients to see the Neighbor at all.
        EnableNeighborReplication(neighbor);

        std::vector<Unreal::UObject*> player_pawns{};
        CollectPlayerPawns(player_pawns);

        Unreal::UObject* target = SelectChaseTarget(player_pawns);
        if (!target)
        {
            return; // nobody in range; leave the task tree alone
        }

        if (target != m_last_target || GetNeighborTarget(neighbor) != target)
        {
            m_last_target = target;
            SetNeighborTarget(neighbor, target);
            BroadcastTarget(target);
        }
    }

    void NeighborSync::BroadcastTarget(Unreal::UObject* target)
    {
        if (!target || !NetTransport::Get().IsServer())
        {
            return;
        }

        NetPacket packet{};
        packet.Type = NetPacketType::NeighborTarget;
        packet.SenderId = NetTransport::Get().GetLocalId();
        packet.ActorName = to_utf8_string(target->GetName());
        packet.ActorHash = NetCodec::HashName(packet.ActorName);

        float x = 0, y = 0, z = 0;
        if (TryGetLocation(target, x, y, z))
        {
            packet.LocationX = x;
            packet.LocationY = y;
            packet.LocationZ = z;
        }

        NetTransport::Get().Send(packet);
    }

    void NeighborSync::Tick(float delta_time)
    {
        if (!m_initialized.load())
        {
            return;
        }

        // Target selection is a server-authoritative decision; a client only
        // mirrors the Neighbor it was spawned with.
        if (!NetTransport::Get().IsServer())
        {
            return;
        }

        MaybeReselect(delta_time);
    }

    // ------------------------------------------------------------------
    // Hook entry point
    // ------------------------------------------------------------------

    void NeighborSync::OnProcessEvent(Unreal::UObject* context, Unreal::UFunction* function)
    {
        if (!m_initialized.load() || !context || !function)
        {
            return;
        }

        // When the Neighbor's own task tree rebuilds or clears its target, the
        // target we set may have been dropped. Re-assert it on the next tick by
        // resetting the timer so the re-selection runs immediately.
        const std::string function_name = to_utf8_string(function->GetName());

        if (function_name.find("Target") == std::string::npos &&
            function_name.find("Reset") == std::string::npos &&
            function_name.find("Clear") == std::string::npos)
        {
            return;
        }

        if (!NetTransport::Get().IsServer())
        {
            return;
        }

        if (m_last_target != nullptr)
        {
            Unreal::UObject* neighbor = FindNeighbor();
            if (neighbor && GetNeighborTarget(neighbor) != m_last_target)
            {
                SetNeighborTarget(neighbor, m_last_target);
            }
        }
    }
} // namespace HNCoop
