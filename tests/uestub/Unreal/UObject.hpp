// Minimal stub of the UEPseudo Unreal/UObject.hpp surface.
// UE defines TCHAR as the character type of FString (wchar_t on Windows).
using TCHAR = wchar_t;
#pragma once
#include <cstdint>
#include <string>

namespace RC::Unreal
{
    class UClass;
    class UWorld;
    class UStruct;
    class UFunction;
    class FProperty;

    struct FString
    {
        FString() = default;
        FString(const wchar_t*) {}
        operator const wchar_t*() const { return nullptr; }
    };

    class UObject
    {
      public:
        UObject* GetOuterPrivate();
        UStruct* GetClassPrivate();
        UWorld* GetWorld();
        FString GetName();
        bool IsUnreachable() const;
        bool IsA(const UClass* cls) const;
        template <typename T> bool IsA() const;
        void ProcessEvent(UFunction* function, void* params);
        bool ProcessConsoleExec(const wchar_t* cmd, class FOutputDevice& out, UObject* executor);
        UFunction* GetFunctionByNameInChain(const struct FName& name);
        bool HasAllFlags(uint32_t) const;
        bool HasAnyFlags(uint32_t) const;
        template <typename T> T* GetValuePtrByPropertyNameInChain(const wchar_t* name);
        virtual ~UObject() = default;
    };

    template <typename T>
    class TArray
    {
      public:
        int32_t Num() const { return 0; }
    };
} // namespace RC::Unreal

// The mod sources refer to the Unreal namespace unqualified.
namespace Unreal = RC::Unreal;

namespace RC::Unreal
{

    class UWorld : public UObject
    {
    };
} // namespace RC::Unreal
