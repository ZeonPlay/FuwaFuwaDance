// Small RAII owners for C handles: one object owns one resource and frees it
// in its destructor, so every exit path (including exceptions) releases it.
#pragma once

#include <cstdio>
#include <memory>
#include <utility>

#include <iconv.h>
#include <unistd.h>

namespace mds {

// Move-only owner of a handle described by Traits:
//   using Type = ...;  static Type Null();  static void Close(Type);
template <typename Traits>
class UniqueHandle {
public:
    using Type = typename Traits::Type;

    UniqueHandle() noexcept = default;
    explicit UniqueHandle(Type h) noexcept : h_(h) {}
    ~UniqueHandle() { reset(); }

    UniqueHandle(UniqueHandle&& o) noexcept : h_(o.release()) {}
    UniqueHandle& operator=(UniqueHandle&& o) noexcept {
        if (this != &o)
            reset(o.release());
        return *this;
    }
    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;

    Type get() const noexcept { return h_; }
    explicit operator bool() const noexcept { return h_ != Traits::Null(); }
    Type release() noexcept { return std::exchange(h_, Traits::Null()); }
    void reset(Type h = Traits::Null()) noexcept {
        const Type old = std::exchange(h_, h);
        if (old != Traits::Null())
            Traits::Close(old);
    }

private:
    Type h_ = Traits::Null();
};

struct FdTraits {
    using Type = int;
    static int Null() noexcept { return -1; }
    static void Close(int fd) noexcept { ::close(fd); }
};
using UniqueFd = UniqueHandle<FdTraits>;

struct IconvTraits {
    using Type = iconv_t;
    static iconv_t Null() noexcept { return reinterpret_cast<iconv_t>(-1); }
    static void Close(iconv_t cd) noexcept { iconv_close(cd); }
};
using UniqueIconv = UniqueHandle<IconvTraits>;

// Pointers freed by a C function: std::unique_ptr with a stateless deleter.
// (Not for std:: functions, whose address may not be taken.)
template <auto Free>
struct FreeWith {
    template <typename T>
    void operator()(T* p) const noexcept {
        Free(p);
    }
};

struct FileCloser {
    void operator()(std::FILE* f) const noexcept { std::fclose(f); }
};
using UniqueFile = std::unique_ptr<std::FILE, FileCloser>;

} // namespace mds
