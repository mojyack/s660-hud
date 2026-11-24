#include <cerrno>

#include <iconv.h>

#include "sjis.hpp"

namespace ftavn {
namespace {
auto convert(const char* const to, const char* const from,
             const std::string_view in) -> std::string {
    const auto cd = iconv_open(to, from);
    if(cd == iconv_t(-1)) {
        return std::string(in);
    }
    auto out   = std::string();
    auto src   = const_cast<char*>(in.data());
    auto left  = in.size();
    auto chunk = std::string(in.size() * 2 + 16, '\0');
    while(left > 0) {
        auto dst  = chunk.data();
        auto room = chunk.size();
        if(iconv(cd, &src, &left, &dst, &room) == size_t(-1)) {
            out.append(chunk.data(), dst);
            if(errno == E2BIG) {
                continue;
            }
            out.push_back('?'); // EILSEQ / EINVAL: skip one byte
            src += 1;
            left -= 1;
            continue;
        }
        out.append(chunk.data(), dst);
    }
    iconv_close(cd);
    return out;
}
} // namespace

auto utf8_to_sjis(const std::string_view utf8) -> std::string {
    return convert("SHIFT_JIS", "UTF-8", utf8);
}

auto sjis_to_utf8(const std::string_view sjis) -> std::string {
    return convert("UTF-8", "SHIFT_JIS", sjis);
}
} // namespace ftavn
