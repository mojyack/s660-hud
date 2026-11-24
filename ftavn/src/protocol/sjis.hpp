#pragma once
#include <string>
#include <string_view>

// Shift-JIS <-> UTF-8 (iconv) for the text fields (app id, screen id, list
// texts). Characters that do not convert become '?'.
namespace ftavn {
auto utf8_to_sjis(std::string_view utf8) -> std::string;
auto sjis_to_utf8(std::string_view sjis) -> std::string;
} // namespace ftavn
