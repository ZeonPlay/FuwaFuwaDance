#include "text.hpp"

#include "raii.hpp"

#include <cerrno>
#include <cstring>
#include <iconv.h>

namespace mds {
namespace {

std::string Convert(const char* to, const char* from, const char* data, std::size_t bytes) {
    const UniqueIconv cd(iconv_open(to, from)); // closed on every return
    if (!cd)
        return std::string(data, bytes);
    std::string out;
    out.resize(bytes * 4 + 16);
    char* in = const_cast<char*>(data);
    std::size_t inLeft = bytes;
    char* dst = out.data();
    std::size_t outLeft = out.size();
    while (inLeft > 0) {
        if (iconv(cd.get(), &in, &inLeft, &dst, &outLeft) == static_cast<std::size_t>(-1)) {
            if (errno == EILSEQ) { // skip one bad byte
                ++in;
                --inLeft;
                continue;
            }
            break; // EINVAL: truncated trailing sequence
        }
    }
    out.resize(out.size() - outLeft);
    return out;
}

} // namespace

std::string Utf16leToUtf8(const char* data, std::size_t bytes) {
    return Convert("UTF-8", "UTF-16LE", data, bytes);
}

std::string FixedSjis(const char* data, std::size_t maxBytes) {
    std::size_t n = 0;
    while (n < maxBytes && data[n] != '\0')
        ++n;
    return std::string(data, n);
}

std::string SjisToUtf8(const char* data, std::size_t maxBytes) {
    const std::string raw = FixedSjis(data, maxBytes);
    return Convert("UTF-8", "CP932", raw.data(), raw.size());
}

std::string Utf8ToSjis(const std::string& utf8) {
    return Convert("CP932", "UTF-8", utf8.data(), utf8.size());
}

} // namespace mds
