#pragma once
#include <Unreal/CoreUObject/UObject/Class.hpp>

namespace RC::Unreal
{
    class FProperty
    {
      public:
        template <typename T> bool IsA() const { return true; }
        template <typename T> T* ContainerPtrToValuePtr(UObject* owner) const { return nullptr; }
        void* ContainerPtrToValuePtr(UObject* owner) const { return nullptr; }
        FName GetName() const { return {}; }
        int32_t GetOffset_Internal() const { return 0; }
    };

    class FFloatProperty : public FProperty {};
    class FBoolProperty : public FProperty
    {
      public:
        bool GetPropertyValue(void* data) const { return false; }
        void SetPropertyValue(void* data, bool v) const {}
    };
    class FIntProperty : public FProperty {};
    class FObjectProperty : public FProperty {};
    class FStrProperty : public FProperty {};
} // namespace RC::Unreal
