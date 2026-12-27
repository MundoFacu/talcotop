// English is the base language: each text is its own key. Other languages are a table in lang.cpp.
#pragma once
#include <string>
void set_language(const std::string& code);         // "en", "es" or "" for the one of the system
const char* _(const char* text);
inline std::string _(const std::string& text) { return _(text.c_str()); }
