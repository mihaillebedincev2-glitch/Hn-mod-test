#pragma once
#include <functional>
#include <string>
#include <String/StringType.hpp>
#include <Input/KeyDef.hpp>
#include <Common.hpp>


namespace RC
{
    using StringType = std::basic_string<CharType>;

    class CppUserModBase
    {
      public:
        StringType ModName{};
        StringType ModVersion{};
        StringType ModDescription{};
        StringType ModAuthors{};
        StringType ModIntendedSDKVersion{};
        virtual ~CppUserModBase() = default;
        virtual void on_unreal_init() {}
        virtual void on_update() {}

      protected:
        void register_keydown_event(Input::Key, const std::function<void()>&, uint8_t custom_data = 0);
    };
} // namespace RC
