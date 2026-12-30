#pragma once
#include <cstdint>
#include <Unreal/UObject.hpp>

namespace RC::Unreal::Hook
{
    using GlobalCallbackId = uint64_t;
    inline constexpr GlobalCallbackId ERROR_ID = ~0ull;

    struct FCallbackOptions
    {
        bool permanent{};
        bool hook_into_engine_callback{};
        const wchar_t* mod_name{};
        const wchar_t* callback_name{};
    };

    template <typename T>
    struct TCallbackIterationData
    {
    };

    template <typename Fn>
    GlobalCallbackId RegisterProcessEventPreCallback(Fn&& fn, FCallbackOptions options = {});
    template <typename Fn>
    GlobalCallbackId RegisterProcessEventPostCallback(Fn&& fn, FCallbackOptions options = {});
    template <typename Fn>
    GlobalCallbackId RegisterEngineTickPreCallback(Fn&& fn, FCallbackOptions options = {});
    bool UnregisterCallback(GlobalCallbackId id);
} // namespace RC::Unreal::Hook
