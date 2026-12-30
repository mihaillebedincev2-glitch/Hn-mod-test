#pragma once
#include <Unreal/UObject.hpp>

namespace RC::Unreal
{
    struct FName
    {
        FName() = default;
        FName(const char* s, int find_flag = 0) {}
        FName(const wchar_t* s, int find_flag = 0) {}
        uint32_t GetComparisonIndex() const { return 0; }
        FString ToString() const { return {}; }
        FString GetFName() const { return {}; }
    };
    inline constexpr int FNAME_Find = 0;

    class UStruct : public UObject
    {
      public:
        FProperty* FindProperty(const FName& name);
        FProperty* GetPropertyByNameInChain(const wchar_t* name);
    };

    class UClass : public UStruct
    {
    };

    class UFunction : public UStruct
    {
      public:
        uint8_t GetNumParms() const { return 0; }
        uint16_t GetReturnValueOffset() const { return 0; }
        uint32_t GetParmsSize() const { return 0; }
    };
} // namespace RC::Unreal
