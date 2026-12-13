// SPDX-License-Identifier: MIT
// Copyright (c) 2026 RadixKit contributors
#pragma once
// Small C++17 stand-ins for the C++20 library pieces RadixKit needs. Under
// C++20, span is std::span and the bit operations forward to <bit>, so the
// code is unchanged there; under C++17 they compile to the same instructions.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <memory>
#include <type_traits>
#if __has_include(<version>)
#include <version>
#endif
#if defined(__cpp_lib_bitops) || defined(__cpp_lib_bit_cast)
#include <bit>
#endif
#if defined(__cpp_lib_span)
#include <span>
#endif
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif

namespace radixkit::detail {

template<class T>
using remove_cvref_t = std::remove_cv_t<std::remove_reference_t<T>>;

#if defined(__cpp_lib_span)
template<class T>
using span = std::span<T>;
#else
// Before C++20, a minimal non-owning view of contiguous records: the subset of
// std::span used internally. Public functions accept any contiguous range.
template<class T>
class span {
  public:
    using element_type = T;
    using value_type = std::remove_cv_t<T>;
    using size_type = std::size_t;
    using iterator = T*;
    using reverse_iterator = std::reverse_iterator<T*>;

    constexpr span() noexcept = default;
    constexpr span(T* data, std::size_t size) noexcept : data_(data), size_(size) {}
    // span<T> converts to span<const T>.
    template<class U, std::enable_if_t<std::is_convertible_v<U (*)[], T (*)[]>, int> = 0>
    constexpr span(const span<U>& other) noexcept : data_(other.data()), size_(other.size()) {}

    constexpr T* data() const noexcept { return data_; }
    constexpr std::size_t size() const noexcept { return size_; }
    constexpr bool empty() const noexcept { return size_ == 0; }
    constexpr T* begin() const noexcept { return data_; }
    constexpr T* end() const noexcept { return data_ + size_; }
    constexpr reverse_iterator rbegin() const noexcept { return reverse_iterator(end()); }
    constexpr reverse_iterator rend() const noexcept { return reverse_iterator(begin()); }
    constexpr T& front() const noexcept { return data_[0]; }
    constexpr T& back() const noexcept { return data_[size_ - 1]; }
    constexpr T& operator[](std::size_t i) const noexcept { return data_[i]; }
    constexpr span first(std::size_t count) const noexcept { return {data_, count}; }
    constexpr span subspan(std::size_t offset) const noexcept {
        return {data_ + offset, size_ - offset};
    }
    constexpr span subspan(std::size_t offset, std::size_t count) const noexcept {
        return {data_ + offset, count};
    }

  private:
    T* data_ = nullptr;
    std::size_t size_ = 0;
};
#endif

// Like std::make_unique_for_overwrite<T[]>: storage is default-initialized,
// so trivially constructible scratch buffers are never zeroed.
template<class T>
std::unique_ptr<T[]> make_scratch(std::size_t n) {
    return std::unique_ptr<T[]>(new T[n]);
}

template<class To, class From>
To bit_cast(const From& from) noexcept {
    static_assert(sizeof(To) == sizeof(From) && std::is_trivially_copyable_v<To> &&
                  std::is_trivially_copyable_v<From>);
#if defined(__cpp_lib_bit_cast)
    return std::bit_cast<To>(from);
#else
    To to;
    std::memcpy(&to, &from, sizeof(To));
    return to;
#endif
}

// The bit operations below take any unsigned integer of at most 64 bits.
template<class T>
unsigned popcount(T x) noexcept {
    static_assert(std::is_unsigned_v<T> && sizeof(T) <= 8);
#if defined(__cpp_lib_bitops)
    return static_cast<unsigned>(std::popcount(x));
#elif defined(__GNUC__) || defined(__clang__)
    return static_cast<unsigned>(__builtin_popcountll(x));
#else
    std::uint64_t v = x;
    v = v - ((v >> 1) & 0x5555555555555555ull);
    v = (v & 0x3333333333333333ull) + ((v >> 2) & 0x3333333333333333ull);
    v = (v + (v >> 4)) & 0x0F0F0F0F0F0F0F0Full;
    return static_cast<unsigned>((v * 0x0101010101010101ull) >> 56);
#endif
}

// Number of trailing zero bits; x must be nonzero.
template<class T>
unsigned countr_zero(T x) noexcept {
    static_assert(std::is_unsigned_v<T> && sizeof(T) <= 8);
#if defined(__cpp_lib_bitops)
    return static_cast<unsigned>(std::countr_zero(x));
#elif defined(__GNUC__) || defined(__clang__)
    return static_cast<unsigned>(__builtin_ctzll(x));
#elif defined(_MSC_VER) && defined(_WIN64)
    unsigned long index;
    _BitScanForward64(&index, x);
    return static_cast<unsigned>(index);
#else
    std::uint64_t v = x;
    unsigned n = 0;
    while (!(v & 1)) {
        v >>= 1;
        ++n;
    }
    return n;
#endif
}

// Number of bits needed to represent x; 0 for x == 0.
template<class T>
unsigned bit_width(T x) noexcept {
    static_assert(std::is_unsigned_v<T> && sizeof(T) <= 8);
#if defined(__cpp_lib_bitops)
    return static_cast<unsigned>(std::bit_width(x));
#elif defined(__GNUC__) || defined(__clang__)
    return x ? 64u - static_cast<unsigned>(__builtin_clzll(x)) : 0u;
#elif defined(_MSC_VER) && defined(_WIN64)
    unsigned long index;
    return _BitScanReverse64(&index, x) ? static_cast<unsigned>(index) + 1 : 0u;
#else
    std::uint64_t v = x;
    unsigned n = 0;
    while (v) {
        v >>= 1;
        ++n;
    }
    return n;
#endif
}
} // namespace radixkit::detail
