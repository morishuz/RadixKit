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
template<bool Inclusive, class T>
inline std::size_t partition(T* a, std::size_t n, T pivot_key) {
    using O = ops<T>;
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
        if (Inclusive ? x <= pivot_key : x < pivot_key)
            *write_left++ = x;
        else
            *--write_right = x;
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
