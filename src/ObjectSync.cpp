// HNCoop - interaction synchronisation implementation.
//
// How the interception works
// --------------------------
// UE4SS' ProcessEvent hook fires for every Blueprint/Native UFUNCTION call.
// The pre-callback receives (context, function) - the object whose function is
// being called and the UFunction itself. From the function's name we can tell
// which interaction is happening; from the context we get the actor that
// performed it.
//
// Hello Neighbor 1's player blueprint drives every interaction through a small
// set of UFUNCTIONs whose names are part of the shipped content (a door's
// "Use"/"Open"/"Close"/"Interact", a lock's "Unlock"/"UseKey", an inventory
// "Pickup"/"AddItem"). Those names are matched case-insensitively and by
// substring so that the mod still fires if an HN1 depot build renames one
// differently, and a miss simply means that interaction is not synced.
//
// Threading
// ---------
// The ProcessEvent hook and Tick() both run on the game thread. The UDP receive
// thread never calls into this class; it only enqueues decoded packets into
// NetTransport, which Tick() drains. Every UObject access below is therefore
// game-thread-only.

#include "ObjectSync.h"

#include <array>
#include <cctype>
#include <cmath>
#include <string>
#include <vector>

#include <Helpers/String.hpp>

#include "MultiplayerManager.h"
#include "NeighborSync.h"
#include "NetTransport.h"

namespace HNCoop
{
    namespace
    {
        // Lower-cases an ASCII name for case-insensitive matching.
        std::string LowerCase(std::string_view text)
        {
            std::string out{};
            out.reserve(text.size());
            for (char c : text)
            {
                out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
            }
            return out;
        }

        // True when `haystack` contains `needle` (both already lower-cased).
        bool Contains(const std::string& haystack, std::string_view needle)
        {
            return haystack.find(needle) != std::string::npos;
        }

        // Reads the name of the object as a UTF-8 std::string via UE4SS's
        // to_utf8_string helper, which handles both char16_t and wchar_t builds.
        //
        // Takes a const pointer because it is only ever used to *read* a name;
        // UEPseudo declares GetName() non-const, so the const is cast away
        // internally rather than propagating the quirk through every caller.
        std::string ObjectName(const Unreal::UObject* object)
        {
            if (!object)
            {
                return {};
            }
            return to_utf8_string(const_cast<Unreal::UObject*>(object)->GetName());
        }

        // ------------------------------------------------------------------
        // World position of an actor.
        //
        // UE4SS reads an actor's position through its RootComponent:
        //   actor->GetValuePtrByPropertyNameInChain<UObject*>("RootComponent")
        //   root->GetValuePtrByPropertyNameInChain<FVector>("RelativeLocation")
        // That is the pattern used by UE4SS' own actor dumper. Doing it by
        // reflection keeps the mod independent of the AActor layout.
        // ------------------------------------------------------------------
        bool TryGetActorLocation(Unreal::UObject* actor, float& out_x, float& out_y, float& out_z)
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

            // GetValuePtrByPropertyNameInChain<FVector> lives on UStruct; the
            // FVector members are exposed as X()/Y()/Z(). The name argument is a
            // TCHAR* in the engine API, so the wide literal is bridged through
            // FromCharTypePtr the same way UE4SS' own dumper does it.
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

        // Squared distance between two points (no sqrt needed for comparisons).
        float DistSquared(float ax, float ay, float az, float bx, float by, float bz)
        {
            const float dx = ax - bx;
            const float dy = ay - by;
            const float dz = az - bz;
            return dx * dx + dy * dy + dz * dz;
        }

        // True when the function is AGameModeBase::PostLogin (or its Blueprint
        // override), which the game mode calls once per joining player.
        bool IsPostLoginCall(const Unreal::UFunction* function)
        {
            if (!function)
            {
                return false;
            }
            const std::string name = LowerCase(ObjectName(function));
            return name == "postlogin";
        }

        // True when the function name looks like "the Neighbor caught a player"
        // or "a player died" - the trigger points HN1 uses to end a run.
        bool ClassifyCatchFunction(const Unreal::UFunction* function)
        {
            if (!function)
            {
                return false;
            }

            const std::string name = LowerCase(ObjectName(function));
            if (name.empty())
            {
                return false;
            }

            // "catch"/"caught"/"kill"/"death"/"gameover"/"lose" all signal the
            // end of a player's run. Checked by substring because HN1's
            // blueprint functions are named per-blueprint.
            static const char* const fragments[] = {"catch", "caught", "kill", "death",
                                                    "gameover", "game_over", "lose"};
            for (const char* fragment : fragments)
            {
                if (name.find(fragment) != std::string::npos)
                {
                    return true;
                }
            }

            return false;
        }

        // True when the function is a *level restart* rather than a catch: those
        // must be suppressed in co-op because they reset the whole map.
        bool IsDeathOrRestartFunction(const Unreal::UFunction* function)
        {
            if (!function)
            {
                return false;
            }

            const std::string name = LowerCase(ObjectName(function));
            static const char* const fragments[] = {"restartlevel", "restart_level", "reloadlevel",
                                                    "reloadlevel", "resetlevel", "loadlevel",
                                                    "openlevel", "travel"};
            for (const char* fragment : fragments)
            {
                if (name.find(fragment) != std::string::npos)
                {
                    return true;
                }
            }

            return false;
        }

        // Resolves the player character that was just caught.
        //
        // The ProcessEvent hook does not expose the call's arguments, so the
        // caught pawn is located by enumeration: whichever player pawn is
        // nearest to the Neighbor at the moment the catch fires, or the first
        // player pawn when the Neighbor cannot be located.
        Unreal::UObject* FindCaughtPlayer(Unreal::UObject* context)
        {
            // If the context itself is a player pawn, that is the one caught.
            if (context && GetBoolProperty(context, "bIsPawn", false))
            {
                return context;
            }

            std::vector<Unreal::UObject*> pawns{};
            NeighborSync::Get().CollectPlayerPawns(pawns);
            if (pawns.empty())
            {
                return nullptr;
            }

            Unreal::UObject* neighbor = NeighborSync::Get().FindNeighbor();
            if (!neighbor)
            {
                return pawns.front();
            }

            float nx = 0, ny = 0, nz = 0;
            if (!TryGetActorLocation(neighbor, nx, ny, nz))
            {
                return pawns.front();
            }

            Unreal::UObject* nearest = nullptr;
            float best_sq = 0.0f;
            for (Unreal::UObject* pawn : pawns)
            {
                if (!pawn)
                {
                    continue;
                }
                float px = 0, py = 0, pz = 0;
                if (!TryGetActorLocation(pawn, px, py, pz))
                {
                    continue;
                }
                const float dist_sq = DistSquared(nx, ny, nz, px, py, pz);
                if (!nearest || dist_sq < best_sq)
                {
                    best_sq = dist_sq;
                    nearest = pawn;
                }
            }

            return nearest ? nearest : pawns.front();
        }

        // Resolves the controller of the player that just logged in.
        //
        // The ProcessEvent hook does not expose the call's arguments, so the
        // joining controller is found by enumeration: it is the PlayerController
        // that is not the local one and that has no pawn yet. That is exactly
        // the state a second player is in when PostLogin fires for them.
        Unreal::UObject* FindJoiningPlayerController()
        {
            std::vector<Unreal::UObject*> controllers{};
            Unreal::UObjectGlobals::FindAllOf(STR("PlayerController"), controllers);

            for (Unreal::UObject* controller : controllers)
            {
                if (!controller)
                {
                    continue;
                }

                // The local controller is the host's own; skip it.
                if (GetBoolProperty(controller, "bIsLocalPlayerController", false))
                {
                    continue;
                }

                // A remote controller without a pawn is one that just joined.
                if (!GetObjectProperty(controller, "Pawn"))
                {
                    return controller;
                }
            }

            return nullptr;
        }


        // Enumerates every actor of the class expected for `kind`.
        //
        // Hello Neighbor 1 does not use a single uniform class for its
        // interactables: doors and windows are commonly derived from AFlat
        // (the "flat actor" base, referenced by ShatalovBehavior as AFlatActor)
        // while locks, switches and pickups use their own Blueprints whose class
        // names are not guaranteed to be stable between builds. So we collect
        // every plausible class name instead of assuming one, and let the
        // caller's hash/name/proximity checks disambiguate.
        //
        // The class names are literals because UE4SS' STR() macro token-pastes
        // (u"..." / L"...") and therefore only accepts a literal, not a runtime
        // char*, so the lookup dispatches on the kind to pick one.
        void FindCandidateActors(InteractionKind kind, std::vector<Unreal::UObject*>& out_actors)
        {
            switch (kind)
            {
            case InteractionKind::DoorToggle:
            case InteractionKind::DoorLock:
                // Doors, windows and locks all descend from the flat actor
                // family in HN1, so gather each class name separately.
                Unreal::UObjectGlobals::FindAllOf(STR("Door"), out_actors);
                Unreal::UObjectGlobals::FindAllOf(STR("Flat"), out_actors);
                Unreal::UObjectGlobals::FindAllOf(STR("Window"), out_actors);
                Unreal::UObjectGlobals::FindAllOf(STR("Lock"), out_actors);
                Unreal::UObjectGlobals::FindAllOf(STR("Switch"), out_actors);
                return;
            case InteractionKind::ItemPickup:
            case InteractionKind::ItemDrop:
                Unreal::UObjectGlobals::FindAllOf(STR("Pickup"), out_actors);
                Unreal::UObjectGlobals::FindAllOf(STR("Item"), out_actors);
                Unreal::UObjectGlobals::FindAllOf(STR("Flat"), out_actors);
                return;
            }
            Unreal::UObjectGlobals::FindAllOf(STR("Actor"), out_actors);
        }

        // Maps an InteractionKind to the wire type.
        NetPacketType ToPacketType(InteractionKind kind)
        {
            switch (kind)
            {
            case InteractionKind::DoorToggle:
                return NetPacketType::DoorInteract;
            case InteractionKind::DoorLock:
                return NetPacketType::LockUnlock;
            case InteractionKind::ItemPickup:
                return NetPacketType::ItemPickup;
            case InteractionKind::ItemDrop:
                return NetPacketType::ItemDrop;
            }
            return NetPacketType::DoorInteract;
        }

        // Reverse mapping; false for packet types that carry no interaction.
        bool FromPacketType(NetPacketType type, InteractionKind& out_kind)
        {
            switch (type)
            {
            case NetPacketType::DoorInteract:
            case NetPacketType::StateSync:
                out_kind = InteractionKind::DoorToggle;
                return true;
            case NetPacketType::LockUnlock:
                out_kind = InteractionKind::DoorLock;
                return true;
            case NetPacketType::ItemPickup:
                out_kind = InteractionKind::ItemPickup;
                return true;
            case NetPacketType::ItemDrop:
                out_kind = InteractionKind::ItemDrop;
                return true;
            default:
                return false;
            }
        }
    } // namespace

    ObjectSync& ObjectSync::Get()
    {
        static ObjectSync instance{};
        return instance;
    }

    void ObjectSync::Initialize()
    {
        if (m_initialized.exchange(true))
        {
            return;
        }

        // Candidate function names, matched case-insensitively by substring at
        // call time; keeps the hook itself free of lookups.
        m_door_functions = {"use", "open", "close", "interact", "toggle"};
        m_lock_functions = {"unlock", "lock", "usekey", "trykey", "key"};
        m_pickup_functions = {"pickup", "additem", "take", "grab", "equip"};
        m_drop_functions = {"dropitem", "drop", "release"};

        LogInfo("ObjectSync initialised");
    }

    void ObjectSync::Shutdown()
    {
        m_initialized.store(false);
        m_door_functions.clear();
        m_lock_functions.clear();
        m_pickup_functions.clear();
        m_drop_functions.clear();
    }

    bool ObjectSync::ClassifyFunction(const Unreal::UFunction* function, InteractionKind& out_kind)
    {
        if (!function)
        {
            return false;
        }

        const std::string name = LowerCase(ObjectName(function));
        if (name.empty())
        {
            return false;
        }

        const ObjectSync& self = ObjectSync::Get();

        // Most specific verbs first: "unlock" also contains "lock", "usekey"
        // contains "use", "dropitem" contains "drop"; classifying the longer
        // form first avoids a door toggle being mistaken for a plain use.
        for (const std::string& candidate : self.m_lock_functions)
        {
            if (Contains(name, candidate))
            {
                out_kind = InteractionKind::DoorLock;
                return true;
            }
        }

        for (const std::string& candidate : self.m_drop_functions)
        {
            if (Contains(name, candidate))
            {
                out_kind = InteractionKind::ItemDrop;
                return true;
            }
        }

        for (const std::string& candidate : self.m_pickup_functions)
        {
            if (Contains(name, candidate))
            {
                out_kind = InteractionKind::ItemPickup;
                return true;
            }
        }

        for (const std::string& candidate : self.m_door_functions)
        {
            if (Contains(name, candidate))
            {
                out_kind = InteractionKind::DoorToggle;
                return true;
            }
        }

        return false;
    }

    bool ObjectSync::BuildEvent(Unreal::UObject* context, Unreal::UFunction* function,
                                InteractionKind kind, InteractionEvent& out_event)
    {
        if (!context || !function)
        {
            return false;
        }

        // The context here is the object the function was invoked on. For a
        // door interaction that is the door actor itself, which is exactly the
        // actor we want to synchronise.
        out_event.Kind = kind;
        out_event.ActorName = ObjectName(context);
        out_event.ActorHash = NetCodec::HashName(out_event.ActorName);
        out_event.SlotIndex = -1;

        // A "toggle" style interaction has no explicit argument: the state
        // afterwards is the inverse of the state now. We read the current state
        // through the actor's own bIsOpen-style flag and flip it, so the relayed
        // event carries the resulting state.
        const bool is_open = GetBoolProperty(context, "bIsOpen", false);
        out_event.bActive = !is_open;

        // The position lets the receiver match the actor even when the name
        // differs between the two instances.
        TryGetActorLocation(context, out_event.LocationX, out_event.LocationY, out_event.LocationZ);

        return !out_event.ActorName.empty();
    }

    bool ObjectSync::OnProcessEvent(Unreal::UObject* context, Unreal::UFunction* function)
    {
        if (!m_initialized.load() || !context || !function)
        {
            return false;
        }

        // A joining player fires AGameModeBase::PostLogin(APlayerController*).
        // UE4SS has no dedicated PostLogin hook, so it is detected here off the
        // ProcessEvent hook; the joining controller is then located by
        // enumeration (see FindJoiningPlayerController).
        if (IsPostLoginCall(function))
        {
            if (Unreal::UObject* new_player = FindJoiningPlayerController())
            {
                MultiplayerManager::Get().HandlePostLogin(new_player);
            }
            return false;
        }

        // Catch / level-restart detection.
        //
        // In co-op a full map reload would reset every door and drop the second
        // player, so we would like to suppress it and respawn only the caught
        // character instead. The ProcessEvent hook is a *pre* callback with a
        // void return, so it cannot cancel the call; UE4SS exposes a console
        // command handler only to Lua, not to C++ mods. The reload therefore
        // still happens for `RestartLevel`-style functions, and this branch only
        // notes it (see the honest limitation in the module README).
        //
        // What we *can* do is handle the "player caught" path ourselves: the
        // respawn that replaces the reload is applied on the server, so the
        // level state survives for the common case where the game calls a
        // catch function rather than travelling.
        if (ClassifyCatchFunction(function))
        {
            if (IsDeathOrRestartFunction(function))
            {
                if (ShouldBlockLevelRestart())
                {
                    LogWarn("A level restart was requested during a co-op session; "
                            "it cannot be cancelled from the ProcessEvent pre-hook");
                }
                return false;
            }

            if (Unreal::UObject* caught = FindCaughtPlayer(context))
            {
                HandlePlayerCaught(caught);
            }
            return false;
        }

        InteractionKind kind{};
        if (!ClassifyFunction(function, kind))
        {
            return false;
        }

        InteractionEvent event{};
        if (!BuildEvent(context, function, kind, event))
        {
            return false;
        }

        // Only the client that actually performed the interaction queues it.
        // The listen server already owns the authoritative state; its own
        // interactions are applied directly through ApplyInteraction and
        // broadcast to clients.
        if (!IsLocalAuthorityFor(context))
        {
            return false;
        }

        {
            std::lock_guard lock{m_queue_mutex};
            m_outbound.push_back(std::move(event));
        }

        return true;
    }

    bool ObjectSync::IsLocalAuthorityFor(Unreal::UObject* actor) const
    {
        // NetMode on the world: 2 = listen server (authoritative), 3 = client.
        if (!actor)
        {
            return false;
        }

        Unreal::UObject* world = actor->GetWorld();
        if (!world)
        {
            return false;
        }

        return GetIntProperty(world, "NetMode", 0) == 3;
    }

    bool ObjectSync::PopEvent(InteractionEvent& out_event)
    {
        std::lock_guard lock{m_queue_mutex};
        if (m_outbound.empty())
        {
            return false;
        }

        out_event = std::move(m_outbound.front());
        m_outbound.erase(m_outbound.begin());
        return true;
    }

    // ------------------------------------------------------------------
    // Inbound side: turn a packet back into an event and resolve the actor
    // ------------------------------------------------------------------

    Unreal::UObject* ObjectSync::ResolveActorByName(const std::string& name)
    {
        if (name.empty())
        {
            return nullptr;
        }

        // Players and Blueprint actors are not addressable by a fixed path, so
        // the name is matched against every live object in the level.
        std::vector<Unreal::UObject*> candidates{};
        Unreal::UObjectGlobals::FindAllOf(STR("Actor"), candidates);

        for (Unreal::UObject* candidate : candidates)
        {
            if (!candidate)
            {
                continue;
            }
            if (ObjectName(candidate) == name)
            {
                return candidate;
            }
        }

        return nullptr;
    }

    Unreal::UObject* ObjectSync::ResolveActorByProximity(const InteractionEvent& event)
    {
        // Used when the two peers named the instance differently. The receiver
        // looks for the closest actor of the expected class whose name also
        // hashes to the sender's hash, within a generous radius.
        constexpr float SearchRadius = 500.0f; // squared below
        const float radius_sq = SearchRadius * SearchRadius;

        std::vector<Unreal::UObject*> candidates{};
        FindCandidateActors(event.Kind, candidates);

        Unreal::UObject* best = nullptr;
        float best_dist_sq = radius_sq;

        for (Unreal::UObject* candidate : candidates)
        {
            if (!candidate)
            {
                continue;
            }

            // Names may carry different prefixes; the tail must still match.
            const std::string candidate_name = ObjectName(candidate);
            if (NetCodec::HashName(candidate_name) != event.ActorHash)
            {
                continue;
            }

            float x = 0, y = 0, z = 0;
            if (!TryGetActorLocation(candidate, x, y, z))
            {
                continue;
            }

            const float dist_sq = DistSquared(x, y, z, event.LocationX, event.LocationY, event.LocationZ);
            if (dist_sq < best_dist_sq)
            {
                best_dist_sq = dist_sq;
                best = candidate;
            }
        }

        return best;
    }

    Unreal::UObject* ObjectSync::ResolveActor(const InteractionEvent& event)
    {
        // 1. Exact name match.
        if (Unreal::UObject* by_name = ResolveActorByName(event.ActorName))
        {
            return by_name;
        }

        // 2. Hash match (catches a name that differs only in casing or that was
        //    truncated by the wire format).
        std::vector<Unreal::UObject*> candidates{};
        FindCandidateActors(event.Kind, candidates);
        for (Unreal::UObject* candidate : candidates)
        {
            if (candidate && NetCodec::HashName(ObjectName(candidate)) == event.ActorHash)
            {
                return candidate;
            }
        }

        // 3. Nearest actor with the right hash within a radius.
        return ResolveActorByProximity(event);
    }

    void ObjectSync::ApplyInteraction(const InteractionEvent& event)
    {
        // Game thread only: resolves the actor and drives the state property.
        Unreal::UObject* actor = ResolveActor(event);
        if (!actor)
        {
            LogWarn("Could not resolve the actor for an incoming interaction: " + event.ActorName);
            return;
        }

        switch (event.Kind)
        {
        case InteractionKind::DoorToggle:
        case InteractionKind::DoorLock:
            // Drive the actor through the same property the game reads, so the
            // door's own Blueprint logic follows along on its next tick.
            SetBoolProperty(actor, "bIsOpen", event.bActive);
            break;

        case InteractionKind::ItemPickup:
        case InteractionKind::ItemDrop:
            // Mark the item as no longer (or again) in the world; the inventory
            // slot is owned by the player blueprint and filled by its own logic.
            SetBoolProperty(actor, "bIsPickup", event.bActive);
            break;
        }
    }

    void ObjectSync::ApplyAndBroadcast(const InteractionEvent& event)
    {
        // Server side: the state is authoritative here, so apply it and then
        // tell every connected client about the resulting state.
        ApplyInteraction(event);

        NetPacket packet{};
        packet.Type = NetPacketType::StateSync;
        packet.SenderId = NetTransport::Get().GetLocalId();
        packet.ActorHash = event.ActorHash;
        packet.ActorName = event.ActorName;
        packet.LocationX = event.LocationX;
        packet.LocationY = event.LocationY;
        packet.LocationZ = event.LocationZ;
        packet.bActive = event.bActive;
        packet.Slot = static_cast<uint8_t>(event.SlotIndex < 0 ? 0xFF : event.SlotIndex);
        packet.StateFlags = event.StateFlags;

        // The sequence is assigned inside the transport when it sends.
        NetTransport::Get().Send(packet);
    }

    // ------------------------------------------------------------------
    // State snapshot / silent correction
    // ------------------------------------------------------------------

    bool ObjectSync::ReadActorState(Unreal::UObject* actor, InteractionEvent& out_event)
    {
        if (!actor)
        {
            return false;
        }

        uint8_t flags = 0;

        // Each bit is read defensively: a missing property simply leaves that
        // bit clear rather than failing the whole snapshot.
        if (GetBoolProperty(actor, "bIsOpen", false))
        {
            flags |= StateFlagOpen;
        }
        if (GetBoolProperty(actor, "bIsLocked", false))
        {
            flags |= StateFlagLocked;
        }
        if (GetBoolProperty(actor, "bIsPickup", false) || GetBoolProperty(actor, "bIsPickedUp", false))
        {
            flags |= StateFlagPickup;
        }
        if (GetBoolProperty(actor, "bIsHidden", false) || GetBoolProperty(actor, "bHidden", false))
        {
            flags |= StateFlagHidden;
        }

        if (flags == 0)
        {
            // The actor exposes none of the known state bits; sending an
            // all-clear snapshot would be meaningless, so skip it.
            return false;
        }

        out_event.ActorName = ObjectName(actor);
        out_event.ActorHash = NetCodec::HashName(out_event.ActorName);
        out_event.StateFlags = flags;
        out_event.bActive = (flags & StateFlagOpen) != 0;
        TryGetActorLocation(actor, out_event.LocationX, out_event.LocationY, out_event.LocationZ);

        // Classify from the state so the receiver knows how to apply it.
        out_event.Kind = (flags & StateFlagLocked) != 0 ? InteractionKind::DoorLock
                                                       : InteractionKind::DoorToggle;

        return !out_event.ActorName.empty();
    }

    void ObjectSync::ApplyStateSync(const InteractionEvent& event)
    {
        // A StateSync is a correction, not a fresh interaction: if the actor
        // already has exactly this state, write nothing. That keeps the client
        // from replaying the open animation and sound every 2 seconds.
        Unreal::UObject* actor = ResolveActor(event);
        if (!actor)
        {
            return;
        }

        const uint8_t local_flags = [&actor]() {
            uint8_t flags = 0;
            if (GetBoolProperty(actor, "bIsOpen", false))
            {
                flags |= StateFlagOpen;
            }
            if (GetBoolProperty(actor, "bIsLocked", false))
            {
                flags |= StateFlagLocked;
            }
            if (GetBoolProperty(actor, "bIsPickup", false) || GetBoolProperty(actor, "bIsPickedUp", false))
            {
                flags |= StateFlagPickup;
            }
            if (GetBoolProperty(actor, "bIsHidden", false) || GetBoolProperty(actor, "bHidden", false))
            {
                flags |= StateFlagHidden;
            }
            return flags;
        }();

        if (local_flags == event.StateFlags)
        {
            return; // already in sync
        }

        // Only the differing bits are touched.
        if ((local_flags & StateFlagOpen) != (event.StateFlags & StateFlagOpen))
        {
            SetBoolProperty(actor, "bIsOpen", (event.StateFlags & StateFlagOpen) != 0);
        }
        if ((local_flags & StateFlagLocked) != (event.StateFlags & StateFlagLocked))
        {
            SetBoolProperty(actor, "bIsLocked", (event.StateFlags & StateFlagLocked) != 0);
        }
        if ((local_flags & StateFlagPickup) != (event.StateFlags & StateFlagPickup))
        {
            const bool picked_up = (event.StateFlags & StateFlagPickup) != 0;
            SetBoolProperty(actor, "bIsPickup", picked_up);
            SetBoolProperty(actor, "bIsPickedUp", picked_up);
        }
        if ((local_flags & StateFlagHidden) != (event.StateFlags & StateFlagHidden))
        {
            const bool hidden = (event.StateFlags & StateFlagHidden) != 0;
            SetBoolProperty(actor, "bIsHidden", hidden);
            SetBoolProperty(actor, "bHidden", hidden);
        }
    }

    void ObjectSync::BroadcastStateSnapshot()
    {
        // Server only: clients never originate a snapshot.
        if (!NetTransport::Get().IsServer())
        {
            return;
        }

        // Collect the interactive actors once, then filter by proximity to any
        // player. Enumerating the whole class and then distance-checking is
        // cheaper than enumerating per player.
        std::vector<Unreal::UObject*> actors{};
        FindCandidateActors(InteractionKind::DoorToggle, actors);
        FindCandidateActors(InteractionKind::ItemPickup, actors);

        if (actors.empty())
        {
            return;
        }

        // Player positions: the server needs to know where to look.
        std::vector<std::array<float, 3>> player_positions{};
        {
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
                    float x = 0, y = 0, z = 0;
                    if (TryGetActorLocation(pawn, x, y, z))
                    {
                        player_positions.push_back({x, y, z});
                    }
                }
            }
        }

        if (player_positions.empty())
        {
            return;
        }

        // Only actors near a player are worth replicating: the level can hold
        // hundreds of doors and the state of the ones nobody can see is not
        // what the clients need to correct.
        constexpr float SyncRadius = 3000.0f;
        const float radius_sq = SyncRadius * SyncRadius;

        int sent = 0;
        for (Unreal::UObject* actor : actors)
        {
            if (!actor)
            {
                continue;
            }

            InteractionEvent event{};
            if (!ReadActorState(actor, event))
            {
                continue;
            }

            bool near_player = false;
            for (const auto& position : player_positions)
            {
                if (DistSquared(event.LocationX, event.LocationY, event.LocationZ,
                                position[0], position[1], position[2]) <= radius_sq)
                {
                    near_player = true;
                    break;
                }
            }
            if (!near_player)
            {
                continue;
            }

            NetPacket packet{};
            packet.Type = NetPacketType::StateSync;
            packet.SenderId = NetTransport::Get().GetLocalId();
            packet.ActorHash = event.ActorHash;
            packet.ActorName = event.ActorName;
            packet.LocationX = event.LocationX;
            packet.LocationY = event.LocationY;
            packet.LocationZ = event.LocationZ;
            packet.bActive = event.bActive;
            packet.Slot = 0xFF;
            packet.StateFlags = event.StateFlags;

            if (NetTransport::Get().Send(packet))
            {
                ++sent;
            }
        }

        if (sent > 0)
        {
            LogInfo("StateSync: sent " + std::to_string(sent) + " actor snapshots");
        }
    }

    bool ObjectSync::ShouldBlockLevelRestart() const
    {
        // Only a live co-op session should suppress the restart: in
        // single-player the normal level reload is the behaviour players expect.
        if (!m_initialized.load())
        {
            return false;
        }

        return NetTransport::Get().IsRunning() &&
               (NetTransport::Get().IsServer() || NetTransport::Get().IsClient());
    }

    bool ObjectSync::RespawnActorAtPlayerStart(Unreal::UObject* actor)
    {
        if (!actor)
        {
            return false;
        }

        // Find a PlayerStart (the level's spawn point) and read its location.
        Unreal::UObject* player_start = Unreal::UObjectGlobals::FindFirstOf(STR("PlayerStart"));
        if (!player_start)
        {
            LogWarn("No PlayerStart in the level; cannot respawn the caught player");
            return false;
        }

        float x = 0, y = 0, z = 0;
        if (!TryGetActorLocation(player_start, x, y, z))
        {
            LogWarn("PlayerStart has no readable location; cannot respawn");
            return false;
        }

        // K2_SetActorLocation is the AActor teleport UFUNCTION that UE4SS
        // documents as available to mods; SetActorLocation is the fallback.
        Unreal::UFunction* set_location = FindFunctionByName(actor, "K2_SetActorLocation");
        if (!set_location)
        {
            set_location = FindFunctionByName(actor, "SetActorLocation");
        }

        if (!set_location)
        {
            LogWarn("SetActorLocation is unavailable; cannot respawn the caught player");
            return false;
        }

        // The reflection call takes the FVector by value, so the parameter
        // buffer starts with its three floats.
        struct SetLocationParams
        {
            Unreal::FVector NewLocation{};
            bool bSweep{};
            Unreal::UObject* OutSweepHitResult{};
            uint8_t Teleport{};
            bool ReturnValue{};
        } params{};

        params.NewLocation.SetX(x);
        params.NewLocation.SetY(y);
        params.NewLocation.SetZ(z);
        params.bSweep = false;

        actor->ProcessEvent(set_location, &params);

        LogInfo("Respawning a caught player at PlayerStart");
        return true;
    }

    void ObjectSync::HandlePlayerCaught(Unreal::UObject* caught_actor)
    {
        if (!caught_actor)
        {
            return;
        }

        // Only a live co-op session changes the vanilla behaviour. In
        // single-player the game's own level restart is what players expect, so
        // the catch is left alone.
        if (!ShouldBlockLevelRestart())
        {
            return;
        }

        // In a co-op session the server is authoritative: it respawns only the
        // caught character instead of letting the game restart the whole level.
        if (!NetTransport::Get().IsServer())
        {
            return;
        }

        LogInfo("Player caught; respawning them without reloading the level");

        const bool respawned = RespawnActorAtPlayerStart(caught_actor);

        // Tell every client about the respawn so they can mirror the position.
        NetPacket packet{};
        packet.Type = NetPacketType::PlayerRespawn;
        packet.SenderId = NetTransport::Get().GetLocalId();
        packet.ActorName = ObjectName(caught_actor);
        packet.ActorHash = NetCodec::HashName(packet.ActorName);

        float x = 0, y = 0, z = 0;
        if (TryGetActorLocation(caught_actor, x, y, z))
        {
            packet.LocationX = x;
            packet.LocationY = y;
            packet.LocationZ = z;
        }

        packet.bActive = respawned;
        NetTransport::Get().Send(packet);
    }

    void ObjectSync::MaybeSendPeriodicSync(float delta_time)
    {
        // Timer is driven from Tick(), which already runs on the game thread
        // inside the EngineTick hook.
        constexpr float SyncIntervalSeconds = 1.5f;

        m_sync_timer += delta_time > 0.0f ? delta_time : 0.0f;
        if (m_sync_timer < SyncIntervalSeconds)
        {
            return;
        }
        m_sync_timer = 0.0f;

        BroadcastStateSnapshot();
    }

    // ------------------------------------------------------------------
    // Tick: the single place the game thread touches network state
    // ------------------------------------------------------------------

    void ObjectSync::Tick(float delta_time)
    {
        if (!m_initialized.load())
        {
            return;
        }

        constexpr int MaxEventsPerTick = 8;

        // --- outbound: interactions performed locally ---------------------
        {
            int processed = 0;
            InteractionEvent event{};
            while (processed < MaxEventsPerTick && PopEvent(event))
            {
                ++processed;

                NetPacket packet{};
                packet.Type = ToPacketType(event.Kind);
                packet.SenderId = NetTransport::Get().GetLocalId();
                packet.ActorHash = event.ActorHash;
                packet.ActorName = event.ActorName;
                packet.LocationX = event.LocationX;
                packet.LocationY = event.LocationY;
                packet.LocationZ = event.LocationZ;
                packet.bActive = event.bActive;
                packet.Slot = static_cast<uint8_t>(event.SlotIndex < 0 ? 0xFF : event.SlotIndex);

                // Client -> server. If the transport is not up (single-player,
                // or a failed bind), the interaction is still applied locally so
                // the game behaves as before.
                if (!NetTransport::Get().Send(packet))
                {
                    ApplyInteraction(event);
                }
            }
        }

        // --- inbound: packets the receive thread queued for us --------------
        {
            int processed = 0;
            NetPacket packet{};
            while (processed < MaxEventsPerTick && NetTransport::Get().PopInbound(packet))
            {
                ++processed;

                // Handshakes and heartbeats carry no actor state.
                if (packet.Type == NetPacketType::Handshake || packet.Type == NetPacketType::Heartbeat)
                {
                    continue;
                }

                // Catch / respawn / neighbor-target packets are handled by the
                // modules that own those subsystems, not here.
                if (packet.Type == NetPacketType::PlayerCaught ||
                    packet.Type == NetPacketType::PlayerRespawn ||
                    packet.Type == NetPacketType::NeighborTarget)
                {
                    continue;
                }

                InteractionKind kind{};
                if (!FromPacketType(packet.Type, kind))
                {
                    continue;
                }

                InteractionEvent event{};
                event.Kind = kind;
                event.ActorName = packet.ActorName;
                event.ActorHash = packet.ActorHash;
                event.LocationX = packet.LocationX;
                event.LocationY = packet.LocationY;
                event.LocationZ = packet.LocationZ;
                event.bActive = packet.bActive;
                event.SlotIndex = packet.Slot == 0xFF ? -1 : static_cast<int>(packet.Slot);
                event.StateFlags = packet.StateFlags;

                if (packet.Type == NetPacketType::StateSync)
                {
                    // A StateSync is a correction, never a fresh interaction: it
                    // only writes the bits that differ so a door does not replay
                    // its animation every time the server reconciles.
                    if (!NetTransport::Get().IsServer())
                    {
                        ApplyStateSync(event);
                    }
                    continue;
                }

                if (NetTransport::Get().IsServer())
                {
                    // Server: authoritative apply, then fan out to all clients.
                    ApplyAndBroadcast(event);
                }
                else
                {
                    // Client: mirror the server's authoritative state.
                    ApplyInteraction(event);
                }
            }
        }

        // --- periodic state reconciliation (server only) --------------------
        MaybeSendPeriodicSync(delta_time);
    }
} // namespace HNCoop
