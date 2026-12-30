#pragma once
#include <String/StringType.hpp>
#include <string>
#include <string_view>

template <typename T> std::string to_utf8_string(T&& arg);
inline std::string to_utf8_string(const RC::StringType& s) { return {}; }
inline std::string to_utf8_string(const wchar_t* s) { return {}; }
template <typename T> std::string to_string(T&&);
template <typename T> RC::StringType ensure_str(T&&);
