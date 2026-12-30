#pragma once
#include <filesystem>
#include <String/StringType.hpp>
#include <Common.hpp>

namespace RC
{
    class SettingsManager
    {
    };

    class UE4SSProgram
    {
      public:
        static SettingsManager settings_manager;
        static UE4SSProgram& get_program();
        std::filesystem::path get_game_executable_directory();
        std::filesystem::path get_module_directory();
        std::filesystem::path get_working_directory();
        std::filesystem::path get_mods_directory();
    };
} // namespace RC
