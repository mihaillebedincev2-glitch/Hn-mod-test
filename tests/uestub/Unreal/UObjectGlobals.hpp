// Minimal stub of Unreal/UObjectGlobals.hpp.
#pragma once
#include <Unreal/UObject.hpp>
#include <vector>
#include <string>

namespace RC::Unreal
{
    enum class LoopAction { Continue, Break };

    namespace UObjectGlobals
    {
        template <typename T>
        T StaticFindObject(UClass* cls, UObject* outer, const wchar_t* name, bool exact = false);

        UObject* FindFirstOf(const wchar_t* class_name);
        template <typename T>
        void FindAllOf(const wchar_t* class_name, std::vector<T>& out);
        void FindAllOf(const wchar_t* class_name, std::vector<UObject*>& out);

        template <typename Fn>
        void ForEachUObject(Fn&& fn);
    } // namespace UObjectGlobals

    class FOutputDevice
    {
      public:
        FOutputDevice() = default;
    };
} // namespace RC::Unreal
