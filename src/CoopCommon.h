// HNCoop - shared declarations for the Hello Neighbor 1 co-op plugin for UE4SS.
//
// API notes (all taken from the UE4SS checkout in ./include/UE4SS):
//  * RC::CppUserModBase            - UE4SS/include/Mod/CppUserModBase.hpp
//  * Unreal::UObjectGlobals        - StaticFindObject<T>, FindFirstOf, FindAllOf,
//                                    StaticConstructObject, ForEachUObject
//  * Unreal::Hook                  - RegisterProcessEventPreCallback/PostCallback,
//                                    RegisterEngineTickPreCallback, UnregisterCallback,
//                                    FCallbackOptions, GlobalCallbackId, ERROR_ID
//  * RC::Output::send(STR(...))    - UE4SS logging, RC::LogLevel for severity
//
// All reflection lookups are by NAME at runtime rather than by hard-coded
// offsets: Hello Neighbor 1 builds differ in class layout and UE4SS is a
// reflection-driven tool, so a name lookup is both safer and build-agnostic.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include <Common.hpp>
#include <Mod/CppUserModBase.hpp>
#include <UE4SSProgram.hpp>
#include <String/StringType.hpp>

#include <Unreal/UObject.hpp>
#include <Unreal/UObjectGlobals.hpp>
#include <Unreal/AActor.hpp>
#include <Unreal/CoreUObject/UObject/Class.hpp>
#include <Unreal/CoreUObject/UObject/UnrealType.hpp>
#include <Unreal/Core/Containers/Array.hpp>
#include <Unreal/NameTypes.hpp>
#include <Unreal/UnrealFlags.hpp>
#include <Unreal/Hooks/Hooks.hpp>

namespace HNCoop
{
    // ------------------------------------------------------------------
    // Logging. Everything goes through RC::Output::send so plugin output
    // lands in UE4SS.log behind a consistent "[HNCoop]" prefix.
    // ------------------------------------------------------------------
    void LogInfo(std::string_view message);
    void LogWarn(std::string_view message);
    void LogError(std::string_view message);

    // ------------------------------------------------------------------
    // Reflection helpers. All null-safe; a missing property or function
    // yields the caller's fallback instead of crashing.
    // ------------------------------------------------------------------

    // Resolves a UClass by full path, e.g. "/Script/Engine.PlayerController".
    Unreal::UClass* FindClass(const char* path);

    // Resolves a UObject by path, e.g. "/Game/Blueprints/BP_Player.BP_Player_C".
    Unreal::UObject* FindObject(const char* path);

    // True when the object is non-null and its class derives from `path`.
    bool IsA(const Unreal::UObject* object, const char* path);

    // The UStruct describing the object's class (UObject::GetClassPrivate()).
    Unreal::UStruct* GetClassStruct(Unreal::UObject* object);

    // Resolves a UFunction declared on the object's class or a superstruct.
    Unreal::UFunction* FindFunctionByName(Unreal::UObject* object, const char* name);

    // Resolves an FProperty declared on the object's class or a superstruct.
    Unreal::FProperty* FindPropertyByName(Unreal::UObject* object, const char* name);

    // Property reads/writes by name. Return `fallback` / false when the
    // property is absent or has an unexpected type.
    float GetFloatProperty(Unreal::UObject* object, const char* name, float fallback = 0.0f);
    bool GetBoolProperty(Unreal::UObject* object, const char* name, bool fallback = false);
    int GetIntProperty(Unreal::UObject* object, const char* name, int fallback = 0);
    bool SetBoolProperty(Unreal::UObject* object, const char* name, bool value);
    bool SetFloatProperty(Unreal::UObject* object, const char* name, float value);
    bool SetIntProperty(Unreal::UObject* object, const char* name, int value);

    // Reads an object (UObject-derived) property by name. Returns nullptr when
    // the property is absent, null, or not an object property.
    Unreal::UObject* GetObjectProperty(Unreal::UObject* object, const char* name);

    // Writes an object (UObject-derived) property by name. Returns false when
    // the property is absent or is not an object property.
    bool SetObjectProperty(Unreal::UObject* object, const char* name, Unreal::UObject* value);

    // ------------------------------------------------------------------
    // Co-op runtime constants shared by MultiplayerManager and ObjectSync.
    // ------------------------------------------------------------------
    inline constexpr int MaxCoopPlayers = 2;
    inline constexpr int CoopDefaultPort = 7777;

    // Engine classes resolved once at hook-install time.
    inline constexpr const char* PlayerControllerClassPath = "/Script/Engine.PlayerController";
    inline constexpr const char* PlayerStateClassPath = "/Script/Engine.PlayerState";
    inline constexpr const char* GameModeClassPath = "/Script/Engine.GameModeBase";
    inline constexpr const char* PawnClassPath = "/Script/Engine.Pawn";
    inline constexpr const char* ActorClassPath = "/Script/Engine.Actor";
} // namespace HNCoop
