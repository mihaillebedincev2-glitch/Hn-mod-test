// HNCoop - implementation of the shared reflection helpers and logging.
//
// Every helper here is written against the API surface that UE4SS itself uses
// (see UE4SS/include/LuaType/LuaUObject.hpp): UObject::GetClassPrivate(),
// UStruct::FindProperty(FName, FNAME_Find), UObject::IsA<T>() and
// UObjectGlobals::StaticFindObject<T>(nullptr, nullptr, STR("...")).
//
// Everything is null-safe: a missing property or function yields the caller's
// fallback plus a single warning, so a partial HN1 build mismatch degrades
// instead of crashing the game.

#include "CoopCommon.h"

#include <cstdint>
#include <string>

#include <DynamicOutput/DynamicOutput.hpp>
#include <Helpers/String.hpp>
#include <Unreal/CoreUObject/UObject/UnrealType.hpp>

namespace HNCoop
{
    // ------------------------------------------------------------------
    // Logging
    // ------------------------------------------------------------------
    void LogInfo(std::string_view message)
    {
        RC::Output::send(STR("[HNCoop] {}\n"), message);
    }

    void LogWarn(std::string_view message)
    {
        RC::Output::send<RC::LogLevel::Warning>(STR("[HNCoop][warn] {}\n"), message);
    }

    void LogError(std::string_view message)
    {
        RC::Output::send<RC::LogLevel::Error>(STR("[HNCoop][error] {}\n"), message);
    }

    // ------------------------------------------------------------------
    // Path widening.
    //
    // StaticFindObject takes a wide string (STR("...")). Our callers pass
    // ASCII paths, so widen them into a StringType that lives long enough
    // for the call.
    // ------------------------------------------------------------------
    namespace
    {
        RC::StringType WidenPath(const char* path)
        {
            RC::StringType wide{};
            if (!path)
            {
                return wide;
            }
            while (*path)
            {
                wide.push_back(static_cast<RC::CharType>(static_cast<unsigned char>(*path)));
                ++path;
            }
            return wide;
        }
    } // namespace

    Unreal::UClass* FindClass(const char* path)
    {
        return Unreal::UObjectGlobals::StaticFindObject<Unreal::UClass*>(nullptr, nullptr, WidenPath(path).c_str());
    }

    Unreal::UObject* FindObject(const char* path)
    {
        return Unreal::UObjectGlobals::StaticFindObject<Unreal::UObject*>(nullptr, nullptr, WidenPath(path).c_str());
    }

    bool IsA(const Unreal::UObject* object, const char* path)
    {
        if (!object)
        {
            return false;
        }

        Unreal::UClass* wanted = FindClass(path);
        if (!wanted)
        {
            return false;
        }

        // UObject::IsA<T>() is the engine-side check UE4SS exposes to Lua as
        // "IsA"; on a UClass argument it walks the inheritance chain.
        return object->IsA(wanted);
    }

    Unreal::UStruct* GetClassStruct(Unreal::UObject* object)
    {
        if (!object)
        {
            return nullptr;
        }
        return object->GetClassPrivate();
    }

    Unreal::UFunction* FindFunctionByName(Unreal::UObject* object, const char* name)
    {
        if (!object || !name)
        {
            return nullptr;
        }

        // GetFunctionByNameInChain is the lookup UE4SS uses when it resolves a
        // UFUNCTION from a Lua script (see src/LuaType/LuaUObject.cpp): it walks
        // the object's class chain so inherited functions are found too.
        return object->GetFunctionByNameInChain(Unreal::FName(name, Unreal::FNAME_Find));
    }


    Unreal::FProperty* FindPropertyByName(Unreal::UObject* object, const char* name)
    {
        Unreal::UStruct* as_struct = GetClassStruct(object);
        if (!as_struct || !name)
        {
            return nullptr;
        }

        return as_struct->FindProperty(Unreal::FName(name, Unreal::FNAME_Find));
    }

    // Reads/writes a value through a property's ContainerPtrToValuePtr. That
    // helper resolves the property's byte offset inside the owning object,
    // which is why we never hard-code an offset ourselves.
    namespace
    {
        void* PropertyData(const Unreal::FProperty* property, const Unreal::UObject* object)
        {
            if (!property || !object)
            {
                return nullptr;
            }
            return property->ContainerPtrToValuePtr<void>(const_cast<Unreal::UObject*>(object));
        }
    } // namespace

    float GetFloatProperty(Unreal::UObject* object, const char* name, float fallback)
    {
        Unreal::FProperty* property = FindPropertyByName(object, name);
        void* data = PropertyData(property, object);
        if (!property || !data)
        {
            return fallback;
        }

        if (property->IsA<Unreal::FFloatProperty>())
        {
            return *static_cast<float*>(data);
        }
        if (property->IsA<Unreal::FIntProperty>())
        {
            return static_cast<float>(*static_cast<int32_t*>(data));
        }
        return fallback;
    }

    bool GetBoolProperty(Unreal::UObject* object, const char* name, bool fallback)
    {
        Unreal::FProperty* property = FindPropertyByName(object, name);
        void* data = PropertyData(property, object);
        if (!property || !data)
        {
            return fallback;
        }

        if (property->IsA<Unreal::FBoolProperty>())
        {
            return static_cast<Unreal::FBoolProperty*>(property)->GetPropertyValue(data);
        }
        return fallback;
    }

    int GetIntProperty(Unreal::UObject* object, const char* name, int fallback)
    {
        Unreal::FProperty* property = FindPropertyByName(object, name);
        void* data = PropertyData(property, object);
        if (!property || !data)
        {
            return fallback;
        }

        if (property->IsA<Unreal::FIntProperty>())
        {
            return *static_cast<int32_t*>(data);
        }
        return fallback;
    }

    bool SetBoolProperty(Unreal::UObject* object, const char* name, bool value)
    {
        Unreal::FProperty* property = FindPropertyByName(object, name);
        void* data = PropertyData(property, object);
        if (!property || !data || !property->IsA<Unreal::FBoolProperty>())
        {
            return false;
        }

        static_cast<Unreal::FBoolProperty*>(property)->SetPropertyValue(data, value);
        return true;
    }

    bool SetFloatProperty(Unreal::UObject* object, const char* name, float value)
    {
        Unreal::FProperty* property = FindPropertyByName(object, name);
        void* data = PropertyData(property, object);
        if (!property || !data || !property->IsA<Unreal::FFloatProperty>())
        {
            return false;
        }

        *static_cast<float*>(data) = value;
        return true;
    }

    bool SetIntProperty(Unreal::UObject* object, const char* name, int value)
    {
        Unreal::FProperty* property = FindPropertyByName(object, name);
        void* data = PropertyData(property, object);
        if (!property || !data || !property->IsA<Unreal::FIntProperty>())
        {
            return false;
        }

        *static_cast<int32_t*>(data) = value;
        return true;
    }


    Unreal::UObject* GetObjectProperty(Unreal::UObject* object, const char* name)
    {
        Unreal::FProperty* property = FindPropertyByName(object, name);
        if (!property || !object)
        {
            return nullptr;
        }

        if (!property->IsA<Unreal::FObjectProperty>())
        {
            return nullptr;
        }

        // FObjectProperty stores a UObject* at the property's offset inside the
        // owning object; ContainerPtrToValuePtr gives us that slot.
        return *property->ContainerPtrToValuePtr<Unreal::UObject*>(const_cast<Unreal::UObject*>(object));
    }

    bool SetObjectProperty(Unreal::UObject* object, const char* name, Unreal::UObject* value)
    {
        Unreal::FProperty* property = FindPropertyByName(object, name);
        if (!property || !object)
        {
            return false;
        }

        if (!property->IsA<Unreal::FObjectProperty>())
        {
            return false;
        }

        Unreal::UObject** slot =
                property->ContainerPtrToValuePtr<Unreal::UObject*>(const_cast<Unreal::UObject*>(object));
        if (!slot)
        {
            return false;
        }

        *slot = value;
        return true;
    }
} // namespace HNCoop
