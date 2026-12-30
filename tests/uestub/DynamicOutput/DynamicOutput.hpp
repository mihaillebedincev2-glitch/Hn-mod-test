#pragma once
#include <String/StringType.hpp>
#include <cstdint>

namespace RC
{
    namespace File
    {
        using StringType = ::RC::StringType;
        using StringViewType = ::RC::StringViewType;
    } // namespace File

    namespace Color
    {
        enum Color { Default, NoColor, Cyan, Yellow, Red, Green, Blue, Purple };
    }
    namespace LogLevel
    {
        enum LogLevel { Default = Color::Default, Normal = Color::NoColor, Verbose, Warning, Error };
    }
    namespace Output
    {
        template <typename... Args>
        void send(File::StringViewType content, Args...) {}
        template <LogLevel::LogLevel LL, typename... Args>
        void send(File::StringViewType content, Args...) {}
    } // namespace Output
} // namespace RC
