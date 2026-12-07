// Text encoding helpers: PMX uses UTF-16LE or UTF-8, PMD/VMD use Shift-JIS
// (code page 932).  Bone and morph names are matched between files on their
// CP932 bytes, exactly like MikuMikuDance does.
#pragma once

#include <cstddef>
#include <string>

namespace mds {

std::string Utf16leToUtf8(const char* data, std::size_t bytes);
// Decodes up to maxBytes or the first NUL.  Invalid / truncated trailing
// sequences (VMD names are cut at 15 bytes) are dropped.
std::string SjisToUtf8(const char* data, std::size_t maxBytes);
std::string Utf8ToSjis(const std::string& utf8);
// CP932 bytes up to the first NUL, at most maxBytes.
std::string FixedSjis(const char* data, std::size_t maxBytes);

} // namespace mds
