// SPDX-License-Identifier: MIT
// Copyright (c) 2026 RadixKit contributors
//
// ISA-independent half of the vectorized quicksort. simd_sort.hpp includes
// this file once per instruction set, inside that set's namespace and target
// region, after defining ops<T> for it. Not a standalone header.

// ---- Bitonic network over N vectors (N * W keys, ascending, row-major).
// Uses the all-ascending formulation: each merge stage begins with a "flip"
// step comparing i with i ^ (K - 1), followed by half-cleaner steps i ^ J.

template<class T, int N, int K>
inline void bitonic_flip(typename ops<T>::V* v) {
    using O = ops<T>;
    constexpr int W = O::W;
    if constexpr (K <= W) {
        for (int p = 0; p < N; ++p)
            v[p] = O::template minmax<simd_common::lane_bits<W>(K / 2)>(
                v[p], O::template xor_lanes<K - 1>(v[p]));
    } else {
        constexpr int G = K / W;
        for (int p = 0; p < N; ++p) {
            if (p & (G / 2)) continue;
            const int q = p ^ (G - 1);
            const auto b = O::template xor_lanes<W - 1>(v[q]);
            const auto lo = O::min(v[p], b), hi = O::max(v[p], b);
            v[p] = lo;
            v[q] = O::template xor_lanes<W - 1>(hi);
        }
    }
}

template<class T, int N, int J>
inline void bitonic_clean(typename ops<T>::V* v) {
    using O = ops<T>;
    constexpr int W = O::W;
    if constexpr (J >= 1) {
        if constexpr (J >= W) {
            constexpr int D = J / W;
            for (int p = 0; p < N; ++p) {
                if (p & D) continue;
                const auto lo = O::min(v[p], v[p + D]), hi = O::max(v[p], v[p + D]);
                v[p] = lo;
                v[p + D] = hi;
            }
        } else {
            for (int p = 0; p < N; ++p)
                v[p] = O::template minmax<simd_common::lane_bits<W>(J)>(
                    v[p], O::template xor_lanes<J>(v[p]));
        }
        bitonic_clean<T, N, J / 2>(v);
    }
}

template<class T, int N, int K = 2>
inline void bitonic_sort(typename ops<T>::V* v) {
    if constexpr (K <= N * ops<T>::W) {
        bitonic_flip<T, N, K>(v);
        bitonic_clean<T, N, K / 4>(v);
        bitonic_sort<T, N, K * 2>(v);
    }
}

// Sorts n <= N * W keys, padded with the maximum key.
template<class T, int N>
inline void sort_vectors(T* a, std::size_t n) {
    using O = ops<T>;
    constexpr int W = O::W;
    alignas(64) T buffer[N * W];
    std::memcpy(buffer, a, n * sizeof(T));
    std::fill(buffer + n, buffer + N * W, std::numeric_limits<T>::max());
    typename O::V v[N];
    for (int p = 0; p < N; ++p)
        v[p] = O::load(buffer + p * W);
    bitonic_sort<T, N>(v);
    for (int p = 0; p < N; ++p)
        O::store(buffer + p * W, v[p]);
    std::memcpy(a, buffer, n * sizeof(T));
}

// ---- Column-major network for N >= W vectors. Key i lives in vector i % N,
// lane i / N, so the first log2(N) index bits select a vector and their
// compare-exchanges need no shuffles; only higher bits use lane permutes.
// The result is transposed back to row-major order (W x W blocks).

template<class T, int N, int K>
inline void column_flip(typename ops<T>::V* v) {
    using O = ops<T>;
    constexpr int W = O::W;
    if constexpr (K <= N) {
        for (int p = 0; p < N; ++p) {
            if (p & (K / 2)) continue;
            const int q = p ^ (K - 1);
            const auto lo = O::min(v[p], v[q]), hi = O::max(v[p], v[q]);
            v[p] = lo;
            v[q] = hi;
        }
    } else {
        constexpr int X = K / N - 1;
        constexpr unsigned bits = simd_common::lane_bits<W>(K / (2 * N));
        for (int p = 0; p < N / 2; ++p) {
            const int q = N - 1 - p;
            const auto b = O::template xor_lanes<X>(v[q]);
            const auto lo = O::min(v[p], b), hi = O::max(v[p], b);
            v[p] = O::template blend<bits>(lo, hi);
            v[q] = O::template xor_lanes<X>(O::template blend<bits>(hi, lo));
        }
    }
}

template<class T, int N, int J>
inline void column_clean(typename ops<T>::V* v) {
    using O = ops<T>;
    constexpr int W = O::W;
    if constexpr (J >= 1) {
        if constexpr (J < N) {
            for (int p = 0; p < N; ++p) {
                if (p & J) continue;
                const auto lo = O::min(v[p], v[p + J]), hi = O::max(v[p], v[p + J]);
                v[p] = lo;
                v[p + J] = hi;
            }
        } else {
            for (int p = 0; p < N; ++p)
                v[p] = O::template minmax<simd_common::lane_bits<W>(J / N)>(
                    v[p], O::template xor_lanes<J / N>(v[p]));
        }
        column_clean<T, N, J / 2>(v);
    }
}

// Sorting networks for independent columns (Dobbelaere's list; the
// 16-input network is Green's, 60 comparators).
template<int N>
struct column_network;
template<>
struct column_network<4> {
    static constexpr std::uint8_t pairs[][2] = {{0, 2}, {1, 3}, {0, 1}, {2, 3}, {1, 2}};
};
template<>
struct column_network<8> {
    static constexpr std::uint8_t pairs[][2] = {
        {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}, {0, 1}, {2, 3},
        {4, 5}, {6, 7}, {2, 4}, {3, 5}, {1, 4}, {3, 6}, {1, 2}, {3, 4}, {5, 6}};
};
template<>
struct column_network<16> {
    static constexpr std::uint8_t pairs[][2] = {
        {0, 1},   {2, 3},   {4, 5},  {6, 7},   {8, 9},   {10, 11}, {12, 13}, {14, 15}, {0, 2},
        {1, 3},   {4, 6},   {5, 7},  {8, 10},  {9, 11},  {12, 14}, {13, 15}, {0, 4},   {1, 5},
        {2, 6},   {3, 7},   {8, 12}, {9, 13},  {10, 14}, {11, 15}, {0, 8},   {1, 9},   {2, 10},
        {3, 11},  {4, 12},  {5, 13}, {6, 14},  {7, 15},  {5, 10},  {6, 9},   {3, 12},  {7, 11},
        {13, 14}, {4, 8},   {1, 2},  {1, 4},   {7, 13},  {2, 8},   {11, 14}, {2, 4},   {5, 6},
        {9, 10},  {11, 13}, {3, 8},  {7, 12},  {3, 5},   {6, 8},   {7, 9},   {10, 12}, {3, 4},
        {5, 6},   {7, 8},   {9, 10}, {11, 12}, {6, 7},   {8, 9}};
};

// With ColumnsOnly, stops after sorting the columns.
template<class T, int N, int K = 2, bool ColumnsOnly = false>
inline void column_sort(typename ops<T>::V* v) {
    using O = ops<T>;
    if constexpr (K == 2 && N > 16) {
        for (int h = 0; h < N; h += 16)
            column_sort<T, 16, 2, true>(v + h);
        column_sort<T, N, 32>(v);
    } else if constexpr (K == 2) {
        for (const auto& pq : column_network<N>::pairs) {
            const auto lo = O::min(v[pq[0]], v[pq[1]]), hi = O::max(v[pq[0]], v[pq[1]]);
            v[pq[0]] = lo;
            v[pq[1]] = hi;
        }
        if constexpr (!ColumnsOnly) column_sort<T, N, 2 * N>(v);
    } else if constexpr (K <= N * O::W) {
        column_flip<T, N, K>(v);
        column_clean<T, N, K / 4>(v);
        column_sort<T, N, K * 2>(v);
    }
}

// Transposes each block of W vectors: stage S swaps lane bit S with vector bit S.
template<class T, int N, int S = 1>
inline void transpose_blocks(typename ops<T>::V* v) {
    using O = ops<T>;
    constexpr int W = O::W;
    if constexpr (S < W) {
        constexpr unsigned bits = simd_common::lane_bits<W>(S);
        for (int p = 0; p < N; ++p) {
            if (p & S) continue;
            const auto a = v[p], b = v[p + S];
            v[p] = O::template blend<bits>(a, O::template xor_lanes<S>(b));
            v[p + S] = O::template blend<bits>(O::template xor_lanes<S>(a), b);
        }
        transpose_blocks<T, N, S * 2>(v);
    }
}

template<class T, int N>
inline void sort_columns(T* a, std::size_t n) {
    using O = ops<T>;
    constexpr int W = O::W;
    static_assert(N % W == 0);
    alignas(64) T buffer[N * W];
    std::memcpy(buffer, a, n * sizeof(T));
    std::fill(buffer + n, buffer + N * W, std::numeric_limits<T>::max());
    typename O::V v[N];
    for (int p = 0; p < N; ++p)
        v[p] = O::load(buffer + p * W);
    column_sort<T, N>(v);
    transpose_blocks<T, N>(v);
    constexpr int C = N / W;
    for (int b = 0; b < C; ++b)
        for (int l = 0; l < W; ++l)
            O::store(buffer + (l * C + b) * W, v[b * W + l]);
    std::memcpy(a, buffer, n * sizeof(T));
}

template<class T>
inline void small_sort(T* a, std::size_t n) {
    using O = ops<T>;
    constexpr std::size_t W = O::W;
    constexpr int B = O::base_vectors;
    if (n < 2) return;
    const std::size_t vectors = (n + W - 1) / W;
    if (vectors <= 1) return sort_vectors<T, 1>(a, n);
    if constexpr (W > 2)
        if (vectors <= 2) return sort_vectors<T, 2>(a, n);
    if constexpr (W > 4) {
        if (vectors <= 4) return sort_vectors<T, 4>(a, n);
    } else {
        if (vectors <= 4) return sort_columns<T, 4>(a, n);
    }
    if constexpr (W > 8) {
        if (vectors <= 8) return sort_vectors<T, 8>(a, n);
    } else {
        if (vectors <= 8) return sort_columns<T, 8>(a, n);
    }
    if constexpr (B >= 16) {
        if (vectors <= 16) return sort_columns<T, 16>(a, n);
    }
    if constexpr (B >= 32) return sort_columns<T, 32>(a, n);
}

// ---- Partition. Keys for which the predicate holds (key < pivot, or
// key <= pivot when Inclusive) move to the front; returns their count.
// Requires n >= (2 * U + 1) * W. The first and last U vectors are held back
// so that each side always has room for U full unmasked stores; the n % W
// tail keys and the held vectors are placed with scalar code at the end.
// Reading U vectors per step amortizes the unpredictable choice of side.
//
// O supplies the comparisons. ops<T> compares stored keys directly; a
// key_view compares an order image computed in registers, and pivot_key is
// then an image too.
template<bool Inclusive, class T, class O = ops<T>>
inline std::size_t partition(T* a, std::size_t n, T pivot_key) {
    using V = typename O::V;
    constexpr std::size_t W = O::W;
    constexpr std::size_t U = O::unroll;
    constexpr std::size_t S = U * W;
    const V pivot = O::set1(pivot_key);
    const std::size_t tail = n % S;
    alignas(64) T spare[3 * S];
    std::memcpy(spare + 2 * S, a + n - tail, tail * sizeof(T));
    for (std::size_t u = 0; u < U; ++u) {
        O::store(spare + u * W, O::load(a + u * W));
        O::store(spare + S + u * W, O::load(a + n - tail - S + u * W));
    }
    T* read_left = a + S;
    T* read_right = a + n - tail - S;
    T* write_left = a;
    T* write_right = a + n;
    while (read_left != read_right) {
        // Branch-free side choice: the comparison is unpredictable.
        const bool left =
            std::size_t(read_left - write_left) <= std::size_t(write_right - read_right);
        const T* from = left ? read_left : read_right - S;
        read_left += left ? S : 0;
        read_right -= left ? 0 : S;
        V v[U];
        for (std::size_t u = 0; u < U; ++u)
            v[u] = O::load(from + u * W);
        for (std::size_t u = 0; u < U; ++u) {
            unsigned mask;
            if constexpr (Inclusive)
                mask = O::not_above(v[u], pivot);
            else
                mask = O::below(v[u], pivot);
            const unsigned low = simd_common::popcount32(mask);
            O::store_split(v[u], mask, low, write_left, write_right);
            write_left += low;
            write_right -= W - low;
        }
    }
    // Place the held-back keys: whole vectors while both sides have room
    // for unmasked stores, then through a scratch vector, then scalar.
    const T* held = spare;
    std::size_t count = 2 * S + tail;
    for (; count >= W; count -= W, held += W) {
        const V v = O::load(held);
        unsigned mask;
        if constexpr (Inclusive)
            mask = O::not_above(v, pivot);
        else
            mask = O::below(v, pivot);
        const unsigned low = simd_common::popcount32(mask), high = unsigned(W) - low;
        if (std::size_t(write_right - write_left) >= 2 * W) {
            O::store_split(v, mask, low, write_left, write_right);
        } else {
            alignas(64) T scratch[2 * W];
            O::store_split(v, mask, low, scratch, scratch + 2 * W);
            std::memcpy(write_left, scratch, low * sizeof(T));
            std::memcpy(write_right - high, scratch + 2 * W - high, high * sizeof(T));
        }
        write_left += low;
        write_right -= high;
    }
    for (std::size_t i = 0; i < count; ++i) {
        const T x = held[i];
        const T key = O::image(x);
        // memcpy: a may hold floats viewed through their bit patterns.
        if (Inclusive ? key <= pivot_key : key < pivot_key)
            std::memcpy(write_left++, &x, sizeof(T));
        else
            std::memcpy(--write_right, &x, sizeof(T));
    }
    return std::size_t(write_left - a);
}

// Median of a pseudo-random sample, sorted by the base-case network. Small
// ranges use one vector of samples so that pivoting stays cheap.
template<class T>
inline T choose_pivot(const T* a, std::size_t n, std::uint64_t& state) {
    constexpr std::size_t max_samples = 64;
    const std::size_t samples = n >= (std::size_t(1) << 16) ? max_samples : 16;
    T sample[max_samples];
    for (std::size_t i = 0; i < samples; ++i) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        sample[i] = a[(state >> 32) * n >> 32];
    }
    small_sort(sample, samples);
    return sample[samples / 2];
}

template<class T>
inline void quicksort_rec(T* a, std::size_t n, int budget, std::uint64_t& state) {
    using O = ops<T>;
    constexpr std::size_t base = std::size_t(O::base_vectors) * O::W;
    static_assert((2 * O::unroll + 1) * O::W <= base);
    while (n > base) {
        if (--budget < 0) {
            std::sort(a, a + n);
            return;
        }
        const T pivot = choose_pivot(a, n, state);
        std::size_t low = partition<false>(a, n, pivot);
        if (low == 0) {
            // pivot is the minimum: peel off every key equal to it.
            low = partition<true>(a, n, pivot);
            a += low;
            n -= low;
            continue;
        }
        if (low < n - low) {
            quicksort_rec(a, low, budget, state);
            a += low;
            n -= low;
        } else {
            quicksort_rec(a + low, n - low, budget, state);
            n = low;
        }
    }
    small_sort(a, n);
}

template<class T>
inline void quicksort(T* a, std::size_t n) {
    std::uint64_t state = 0x9E3779B97F4A7C15ull ^ n;
    const int budget = 2 * simd_common::bit_width(n);
    quicksort_rec(a, n, budget, state);
}

// ---- Selection.

// Compares stored keys through an order-preserving image computed in
// registers: Float maps IEEE 754 bit patterns to unsigned order (every NaN to
// the largest image, as key_codec does), then Mask is applied (the sign bit
// for signed integers, all bits for descending order). Signed, descending and
// floating-point keys therefore need no rewriting pass over memory.
template<class T, bool Float, T Mask>
struct key_view : ops<T> {
    using O = ops<T>;
    using V = typename O::V;
    static constexpr T sign = T(T(1) << (sizeof(T) * 8 - 1));
    static constexpr T infinity = sizeof(T) == 4 ? T(0x7F800000u) : T(0x7FF0000000000000ull);
    static bool is_nan(T x) { return Float && T(x & ~sign) > infinity; }
    static T image(T x) {
        if constexpr (Float)
            x = is_nan(x) ? T(~T(0)) : T(x ^ (T(T(0) - (x >> (sizeof(T) * 8 - 1))) | sign));
        return T(x ^ Mask);
    }
    // Inverse of image for keys that are not NaN.
    static T restore(T u) {
        u = T(u ^ Mask);
        if constexpr (Float) u = (u & sign) ? T(u & ~sign) : T(~u);
        return u;
    }
    static V image(V v) {
        if constexpr (Float) {
            const V flipped = O::bxor(v, O::bor(O::sign_fill(v), O::set1(sign)));
            const V magnitude = O::bxor(O::bor(v, O::set1(sign)), O::set1(sign));
            v = O::set_above(flipped, magnitude, O::set1(infinity));
        }
        if constexpr (Mask != 0) v = O::bxor(v, O::set1(Mask));
        return v;
    }
    static unsigned below(V v, V p) { return O::below(image(v), p); }
    static unsigned not_above(V v, V p) { return O::not_above(image(v), p); }
};

template<class O, class T>
inline T load_image(const T* p) {
    T x;
    std::memcpy(&x, p, sizeof(T));
    return O::image(x);
}

// Sorts n <= base keys by their images.
template<class O, class T>
inline void small_sort_view(T* a, std::size_t n) {
    if constexpr (std::is_same_v<O, ops<T>>) {
        small_sort(a, n);
    } else {
        T buffer[std::size_t(O::base_vectors) * O::W];
        std::memcpy(buffer, a, n * sizeof(T));
        bool nan = false;
        for (std::size_t i = 0; i < n; ++i)
            nan |= O::is_nan(buffer[i]);
        if (nan) {
            // NaN images do not restore to the original bits: sort the keys.
            std::sort(buffer, buffer + n, [](T x, T y) { return O::image(x) < O::image(y); });
        } else {
            for (std::size_t i = 0; i < n; ++i)
                buffer[i] = O::image(buffer[i]);
            small_sort(buffer, n);
            for (std::size_t i = 0; i < n; ++i)
                buffer[i] = O::restore(buffer[i]);
        }
        std::memcpy(a, buffer, n * sizeof(T));
    }
}

// Moves the key of rank k (zero-based, by image) to a[k], with no greater key
// before it and no smaller key after it. Each round partitions around a
// sample key at about the target's relative rank and keeps only the side that
// holds k. When the pivot repeats in the sample (or is the minimum), keys
// equal to it are split off as well, so duplicate-heavy input converges.
// Returns false if the round budget runs out; [first, first + n) then still
// holds rank k, which the caller finishes another way.
template<class T, class O = ops<T>>
inline bool quickselect(T* data, std::size_t& first, std::size_t& n, std::size_t& k) {
    constexpr std::size_t base = std::size_t(O::base_vectors) * O::W;
    constexpr std::size_t max_samples = 64;
    std::uint64_t state = 0x9E3779B97F4A7C15ull ^ n;
    int budget = simd_select_round_limit >= 0 ? simd_select_round_limit
                                              : 2 * simd_common::bit_width(n);
    while (n > base) {
        if (--budget < 0) return false;
        T* a = data + first;
        // Small ranges use one vector of samples so that pivoting stays cheap.
        const std::size_t samples = n >= (std::size_t(1) << 16) ? max_samples : 16;
        T sample[max_samples];
        for (std::size_t i = 0; i < samples; ++i) {
            state ^= state << 13;
            state ^= state >> 7;
            state ^= state << 17;
            sample[i] = load_image<O>(a + ((state >> 32) * n >> 32));
        }
        small_sort(sample, samples);
        const std::size_t at = std::min(samples - 2, std::max<std::size_t>(1, k * samples / n));
        const T pivot = sample[at];
        const bool repeated = sample[at - 1] == pivot || sample[at + 1] == pivot;
        const std::size_t low = partition<false, T, O>(a, n, pivot);
        if (k < low) {
            n = low;
            continue;
        }
        first += low;
        n -= low;
        k -= low;
        if ((low == 0 || repeated) && n > base) {
            // Every remaining key is >= pivot: peel off those equal to it.
            const std::size_t equal = partition<true, T, O>(data + first, n, pivot);
            if (k < equal) return true;
            first += equal;
            n -= equal;
            k -= equal;
        }
    }
    small_sort_view<O>(data + first, n);
    return true;
}
