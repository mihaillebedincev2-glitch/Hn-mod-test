#pragma once
#include <string>
#include <type_traits>

namespace RC
{
#ifdef FORCE_U16
    using CharType = char16_t;
#define STR(str) u##str
#else
    using CharType = wchar_t;
#define STR(str) L##str
#endif
    using StringType = std::basic_string<CharType>;
    using StringViewType = std::basic_string_view<CharType>;

    template <class T>
    auto static ToCharTypePtr(T* ptr)
    {
        using CharPtrType = std::conditional_t<std::is_const_v<T>, const CharType, CharType>*;
        return reinterpret_cast<CharPtrType>(ptr);
    }

    // Mirrors the real UE4SS helper: preserves constness of the input pointer.
    template <class T, class CharT>
    auto static FromCharTypePtr(CharT* ptr)
    {
        using TargetPtrType = std::conditional_t<std::is_const_v<CharT>, const T, T>*;
        return reinterpret_cast<TargetPtrType>(ptr);
    }
} // namespace RC
