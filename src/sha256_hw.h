#ifndef SHA256_HW_H
#define SHA256_HW_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

#include "picosha2.h"

#if defined(__x86_64__) || defined(_M_X64)
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <cpuid.h>
#endif
#include <immintrin.h>
#endif

#if defined(__aarch64__) || defined(_M_ARM64)
#if defined(__clang__) && !defined(__apple_build_version__) && __clang_major__ < 16 && \
    !defined(__ARM_FEATURE_SHA2)
#define SHA256_HW_ARM64_ENABLED 0
#else
#define SHA256_HW_ARM64_ENABLED 1
#endif
#else
#define SHA256_HW_ARM64_ENABLED 0
#endif

#if SHA256_HW_ARM64_ENABLED
#if defined(__linux__)
#include <sys/auxv.h>
#ifdef __has_include
#if __has_include(<asm/hwcap.h>)
#include <asm/hwcap.h>
#endif
#endif
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#define SHA256_HW_UNDEF_NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#define SHA256_HW_UNDEF_WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#ifdef SHA256_HW_UNDEF_NOMINMAX
#undef NOMINMAX
#undef SHA256_HW_UNDEF_NOMINMAX
#endif
#ifdef SHA256_HW_UNDEF_WIN32_LEAN_AND_MEAN
#undef WIN32_LEAN_AND_MEAN
#undef SHA256_HW_UNDEF_WIN32_LEAN_AND_MEAN
#endif
#endif

#if defined(_MSC_VER) && !defined(__clang__)
#include <arm64_neon.h>
#else
#include <arm_neon.h>
#endif
#endif

namespace sha256_hw {

inline constexpr size_t kDigestSize = 32;

namespace detail {

inline constexpr uint32_t kSha256K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5,
    0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
    0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
    0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
    0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5,
    0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

inline void write_be64(uint8_t* out, uint64_t value) {
    out[0] = static_cast<uint8_t>(value >> 56);
    out[1] = static_cast<uint8_t>(value >> 48);
    out[2] = static_cast<uint8_t>(value >> 40);
    out[3] = static_cast<uint8_t>(value >> 32);
    out[4] = static_cast<uint8_t>(value >> 24);
    out[5] = static_cast<uint8_t>(value >> 16);
    out[6] = static_cast<uint8_t>(value >> 8);
    out[7] = static_cast<uint8_t>(value);
}

}  // namespace detail

inline void sha256_fallback(const uint8_t* data, size_t len, uint8_t out[32]) {
    if (len == 0) {
        uint8_t empty = 0;
        picosha2::hash256(&empty, &empty, out, out + kDigestSize);
        return;
    }
    picosha2::hash256(data, data + len, out, out + kDigestSize);
}

#if defined(__x86_64__) || defined(_M_X64)

inline bool cpu_supports_x86_shani() {
#if defined(_MSC_VER)
    int regs[4];
    __cpuid(regs, 0);
    const unsigned max_leaf = static_cast<unsigned>(regs[0]);
    if (max_leaf < 7) {
        return false;
    }
    __cpuid(regs, 1);
    const unsigned ecx = static_cast<unsigned>(regs[2]);
    if ((ecx & (1u << 9)) == 0 || (ecx & (1u << 19)) == 0) {
        return false;
    }
    __cpuidex(regs, 7, 0);
    const unsigned ebx = static_cast<unsigned>(regs[1]);
    return (ebx & (1u << 29)) != 0;
#else
    if (__get_cpuid_max(0, nullptr) < 7) {
        return false;
    }
    unsigned eax = 0, ebx = 0, ecx = 0, edx = 0;
    if (!__get_cpuid(1, &eax, &ebx, &ecx, &edx)) {
        return false;
    }
    if ((ecx & (1u << 9)) == 0 || (ecx & (1u << 19)) == 0) {
        return false;
    }
    __cpuid_count(7, 0, eax, ebx, ecx, edx);
    return (ebx & (1u << 29)) != 0;
#endif
}

#if defined(__GNUC__) || defined(__clang__)
#define SHA256_HW_X86_TARGET __attribute__((target("sha,ssse3,sse4.1")))
#else
#define SHA256_HW_X86_TARGET
#endif

inline SHA256_HW_X86_TARGET
void sha256_x86_shani_compress(__m128i& state0, __m128i& state1, const uint8_t* block) {
    const __m128i swap = _mm_set_epi64x(0x0c0d0e0f08090a0bULL, 0x0405060700010203ULL);
    const __m128i abef_save = state0;
    const __m128i cdgh_save = state1;

    __m128i m0 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(block + 0)), swap);
    __m128i m1 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(block + 16)), swap);
    __m128i m2 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(block + 32)), swap);
    __m128i m3 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(block + 48)), swap);

#define SHA256_HW_X86_KVEC(base) \
    _mm_set_epi32(static_cast<int>(detail::kSha256K[(base) + 3]), \
                  static_cast<int>(detail::kSha256K[(base) + 2]), \
                  static_cast<int>(detail::kSha256K[(base) + 1]), \
                  static_cast<int>(detail::kSha256K[(base) + 0]))

#define SHA256_HW_X86_ROUNDS(msg, base) \
    do { \
        _msg = _mm_add_epi32((msg), SHA256_HW_X86_KVEC(base)); \
        state1 = _mm_sha256rnds2_epu32(state1, state0, _msg); \
        _msg = _mm_shuffle_epi32(_msg, 0x0E); \
        state0 = _mm_sha256rnds2_epu32(state0, state1, _msg); \
    } while (0)

#define SHA256_HW_X86_GROUP(msg, base) \
    do { \
        __m128i _msg; \
        SHA256_HW_X86_ROUNDS(msg, base); \
    } while (0)

#define SHA256_HW_X86_GROUP_MSG1(msg, prev, base) \
    do { \
        __m128i _msg; \
        SHA256_HW_X86_ROUNDS(msg, base); \
        (prev) = _mm_sha256msg1_epu32((prev), (msg)); \
    } while (0)

#define SHA256_HW_X86_GROUP_FULL(msg, next, prev, base) \
    do { \
        __m128i _msg; \
        _msg = _mm_add_epi32((msg), SHA256_HW_X86_KVEC(base)); \
        state1 = _mm_sha256rnds2_epu32(state1, state0, _msg); \
        __m128i _tmp = _mm_alignr_epi8((msg), (prev), 4); \
        (next) = _mm_add_epi32((next), _tmp); \
        (next) = _mm_sha256msg2_epu32((next), (msg)); \
        _msg = _mm_shuffle_epi32(_msg, 0x0E); \
        state0 = _mm_sha256rnds2_epu32(state0, state1, _msg); \
        (prev) = _mm_sha256msg1_epu32((prev), (msg)); \
    } while (0)

#define SHA256_HW_X86_GROUP_MSG2(msg, next, prev, base) \
    do { \
        __m128i _msg; \
        _msg = _mm_add_epi32((msg), SHA256_HW_X86_KVEC(base)); \
        state1 = _mm_sha256rnds2_epu32(state1, state0, _msg); \
        __m128i _tmp = _mm_alignr_epi8((msg), (prev), 4); \
        (next) = _mm_add_epi32((next), _tmp); \
        (next) = _mm_sha256msg2_epu32((next), (msg)); \
        _msg = _mm_shuffle_epi32(_msg, 0x0E); \
        state0 = _mm_sha256rnds2_epu32(state0, state1, _msg); \
    } while (0)

    SHA256_HW_X86_GROUP(m0, 0);
    SHA256_HW_X86_GROUP_MSG1(m1, m0, 4);
    SHA256_HW_X86_GROUP_MSG1(m2, m1, 8);
    SHA256_HW_X86_GROUP_FULL(m3, m0, m2, 12);
    SHA256_HW_X86_GROUP_FULL(m0, m1, m3, 16);
    SHA256_HW_X86_GROUP_FULL(m1, m2, m0, 20);
    SHA256_HW_X86_GROUP_FULL(m2, m3, m1, 24);
    SHA256_HW_X86_GROUP_FULL(m3, m0, m2, 28);
    SHA256_HW_X86_GROUP_FULL(m0, m1, m3, 32);
    SHA256_HW_X86_GROUP_FULL(m1, m2, m0, 36);
    SHA256_HW_X86_GROUP_FULL(m2, m3, m1, 40);
    SHA256_HW_X86_GROUP_FULL(m3, m0, m2, 44);
    SHA256_HW_X86_GROUP_FULL(m0, m1, m3, 48);
    SHA256_HW_X86_GROUP_MSG2(m1, m2, m0, 52);
    SHA256_HW_X86_GROUP_MSG2(m2, m3, m1, 56);
    SHA256_HW_X86_GROUP(m3, 60);

#undef SHA256_HW_X86_GROUP_MSG2
#undef SHA256_HW_X86_GROUP_FULL
#undef SHA256_HW_X86_GROUP_MSG1
#undef SHA256_HW_X86_GROUP
#undef SHA256_HW_X86_ROUNDS
#undef SHA256_HW_X86_KVEC

    state0 = _mm_add_epi32(state0, abef_save);
    state1 = _mm_add_epi32(state1, cdgh_save);
}

inline SHA256_HW_X86_TARGET
void sha256_x86_shani(const uint8_t* data, size_t len, uint8_t out[32]) {
    __m128i state0 = _mm_set_epi32(0x6a09e667, 0xbb67ae85, 0x510e527f, 0x9b05688c);
    __m128i state1 = _mm_set_epi32(0x3c6ef372, 0xa54ff53a, 0x1f83d9ab, 0x5be0cd19);

    const uint8_t* ptr = data;
    size_t remaining = len;
    while (remaining >= 64) {
        sha256_x86_shani_compress(state0, state1, ptr);
        ptr += 64;
        remaining -= 64;
    }

    uint8_t tail[128] = {};
    if (remaining > 0) {
        std::memcpy(tail, ptr, remaining);
    }
    tail[remaining] = 0x80;
    const uint64_t bit_len = static_cast<uint64_t>(len) * 8u;
    if (remaining < 56) {
        detail::write_be64(tail + 56, bit_len);
        sha256_x86_shani_compress(state0, state1, tail);
    } else {
        detail::write_be64(tail + 120, bit_len);
        sha256_x86_shani_compress(state0, state1, tail);
        sha256_x86_shani_compress(state0, state1, tail + 64);
    }

    const __m128i swap = _mm_set_epi64x(0x0c0d0e0f08090a0bULL, 0x0405060700010203ULL);
    __m128i tmp = _mm_shuffle_epi32(state0, 0x1B);
    __m128i s1 = _mm_shuffle_epi32(state1, 0xB1);
    __m128i out0 = _mm_blend_epi16(tmp, s1, 0xF0);
    __m128i out1 = _mm_alignr_epi8(s1, tmp, 8);
    out0 = _mm_shuffle_epi8(out0, swap);
    out1 = _mm_shuffle_epi8(out1, swap);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(out), out0);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(out + 16), out1);
}

#undef SHA256_HW_X86_TARGET

#elif (defined(__aarch64__) || defined(_M_ARM64)) && SHA256_HW_ARM64_ENABLED

inline bool cpu_supports_arm64_sha2() {
#if defined(__linux__)
#ifdef HWCAP_SHA2
    constexpr unsigned long sha2_bit = static_cast<unsigned long>(HWCAP_SHA2);
#else
    constexpr unsigned long sha2_bit = 1UL << 6;
#endif
    return (getauxval(AT_HWCAP) & sha2_bit) != 0;
#elif defined(__APPLE__)
    return true;
#elif defined(_WIN32)
#ifdef PF_ARM_V8_CRYPTO_INSTRUCTIONS_AVAILABLE
    return IsProcessorFeaturePresent(PF_ARM_V8_CRYPTO_INSTRUCTIONS_AVAILABLE) != 0;
#else
    return IsProcessorFeaturePresent(30) != 0;
#endif
#else
    return false;
#endif
}

#if defined(__clang__)
#define SHA256_HW_ARM_TARGET __attribute__((target("sha2")))
#elif defined(__GNUC__)
#define SHA256_HW_ARM_TARGET __attribute__((target("+crypto")))
#else
#define SHA256_HW_ARM_TARGET
#endif

inline SHA256_HW_ARM_TARGET
void sha256_arm64_sha2_compress(uint32x4_t& abcd, uint32x4_t& efgh, const uint8_t* block) {
    const uint32x4_t abcd_orig = abcd;
    const uint32x4_t efgh_orig = efgh;

    uint32x4_t s0 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(block + 0)));
    uint32x4_t s1 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(block + 16)));
    uint32x4_t s2 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(block + 32)));
    uint32x4_t s3 = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(block + 48)));

    uint32x4_t abcd_prev;
    uint32x4_t tmp;

    tmp = vaddq_u32(s0, vld1q_u32(&detail::kSha256K[0]));
    abcd_prev = abcd;
    abcd = vsha256hq_u32(abcd_prev, efgh, tmp);
    efgh = vsha256h2q_u32(efgh, abcd_prev, tmp);

    tmp = vaddq_u32(s1, vld1q_u32(&detail::kSha256K[4]));
    abcd_prev = abcd;
    abcd = vsha256hq_u32(abcd_prev, efgh, tmp);
    efgh = vsha256h2q_u32(efgh, abcd_prev, tmp);

    tmp = vaddq_u32(s2, vld1q_u32(&detail::kSha256K[8]));
    abcd_prev = abcd;
    abcd = vsha256hq_u32(abcd_prev, efgh, tmp);
    efgh = vsha256h2q_u32(efgh, abcd_prev, tmp);

    tmp = vaddq_u32(s3, vld1q_u32(&detail::kSha256K[12]));
    abcd_prev = abcd;
    abcd = vsha256hq_u32(abcd_prev, efgh, tmp);
    efgh = vsha256h2q_u32(efgh, abcd_prev, tmp);

    for (int t = 16; t < 64; t += 16) {
        s0 = vsha256su1q_u32(vsha256su0q_u32(s0, s1), s2, s3);
        tmp = vaddq_u32(s0, vld1q_u32(&detail::kSha256K[t]));
        abcd_prev = abcd;
        abcd = vsha256hq_u32(abcd_prev, efgh, tmp);
        efgh = vsha256h2q_u32(efgh, abcd_prev, tmp);

        s1 = vsha256su1q_u32(vsha256su0q_u32(s1, s2), s3, s0);
        tmp = vaddq_u32(s1, vld1q_u32(&detail::kSha256K[t + 4]));
        abcd_prev = abcd;
        abcd = vsha256hq_u32(abcd_prev, efgh, tmp);
        efgh = vsha256h2q_u32(efgh, abcd_prev, tmp);

        s2 = vsha256su1q_u32(vsha256su0q_u32(s2, s3), s0, s1);
        tmp = vaddq_u32(s2, vld1q_u32(&detail::kSha256K[t + 8]));
        abcd_prev = abcd;
        abcd = vsha256hq_u32(abcd_prev, efgh, tmp);
        efgh = vsha256h2q_u32(efgh, abcd_prev, tmp);

        s3 = vsha256su1q_u32(vsha256su0q_u32(s3, s0), s1, s2);
        tmp = vaddq_u32(s3, vld1q_u32(&detail::kSha256K[t + 12]));
        abcd_prev = abcd;
        abcd = vsha256hq_u32(abcd_prev, efgh, tmp);
        efgh = vsha256h2q_u32(efgh, abcd_prev, tmp);
    }

    abcd = vaddq_u32(abcd, abcd_orig);
    efgh = vaddq_u32(efgh, efgh_orig);
}

inline SHA256_HW_ARM_TARGET
void sha256_arm64_sha2(const uint8_t* data, size_t len, uint8_t out[32]) {
    static constexpr uint32_t kInitialState[8] = {
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
        0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
    };
    uint32x4_t abcd = vld1q_u32(&kInitialState[0]);
    uint32x4_t efgh = vld1q_u32(&kInitialState[4]);

    const uint8_t* ptr = data;
    size_t remaining = len;
    while (remaining >= 64) {
        sha256_arm64_sha2_compress(abcd, efgh, ptr);
        ptr += 64;
        remaining -= 64;
    }

    uint8_t tail[128] = {};
    if (remaining > 0) {
        std::memcpy(tail, ptr, remaining);
    }
    tail[remaining] = 0x80;
    const uint64_t bit_len = static_cast<uint64_t>(len) * 8u;
    if (remaining < 56) {
        detail::write_be64(tail + 56, bit_len);
        sha256_arm64_sha2_compress(abcd, efgh, tail);
    } else {
        detail::write_be64(tail + 120, bit_len);
        sha256_arm64_sha2_compress(abcd, efgh, tail);
        sha256_arm64_sha2_compress(abcd, efgh, tail + 64);
    }

    uint32_t words[8];
    vst1q_u32(&words[0], abcd);
    vst1q_u32(&words[4], efgh);
    for (size_t i = 0; i < 8; ++i) {
        out[4 * i + 0] = static_cast<uint8_t>(words[i] >> 24);
        out[4 * i + 1] = static_cast<uint8_t>(words[i] >> 16);
        out[4 * i + 2] = static_cast<uint8_t>(words[i] >> 8);
        out[4 * i + 3] = static_cast<uint8_t>(words[i]);
    }
}

#undef SHA256_HW_ARM_TARGET

#endif

using HashFn = void (*)(const uint8_t*, size_t, uint8_t[32]);

inline HashFn select_hash_fn() {
#if defined(__x86_64__) || defined(_M_X64)
    if (cpu_supports_x86_shani()) {
        return &sha256_x86_shani;
    }
#elif (defined(__aarch64__) || defined(_M_ARM64)) && SHA256_HW_ARM64_ENABLED
    if (cpu_supports_arm64_sha2()) {
        return &sha256_arm64_sha2;
    }
#endif
    return &sha256_fallback;
}

inline HashFn cached_hash_fn() {
    static const HashFn fn = select_hash_fn();
    return fn;
}

inline bool hw_accelerated() {
    return cached_hash_fn() != &sha256_fallback;
}

inline void sha256(const uint8_t* data, size_t len, uint8_t out[32]) {
    cached_hash_fn()(data, len, out);
}

inline void sha256(std::span<const uint8_t> data, std::span<uint8_t, kDigestSize> out) {
    sha256(data.data(), data.size(), out.data());
}

}  // namespace sha256_hw

#endif  // SHA256_HW_H
