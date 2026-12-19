#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "vdf.h"
#include "create_discriminant.h"
#include "proof_common.h"
#include "sha256_hw.h"

namespace {

using sha256_hw_test_digest = std::array<uint8_t, sha256_hw::kDigestSize>;

std::string sha256_hw_test_to_hex(const uint8_t* bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (size_t i = 0; i < sha256_hw::kDigestSize; ++i) {
        out.push_back(kHex[bytes[i] >> 4]);
        out.push_back(kHex[bytes[i] & 0x0F]);
    }
    return out;
}

using sha256_hw_test_fn = void (*)(const uint8_t*, size_t, uint8_t[32]);

void sha256_hw_test_check_vector(sha256_hw_test_fn fn, const std::vector<uint8_t>& input,
                                 const char* expected) {
    sha256_hw_test_digest out{};
    fn(input.data(), input.size(), out.data());
    EXPECT_EQ(sha256_hw_test_to_hex(out.data()), expected);
}

void sha256_hw_test_check_direct(const std::vector<uint8_t>& input, const char* expected) {
#if defined(__x86_64__) || defined(_M_X64)
    if (sha256_hw::cpu_supports_x86_shani()) {
        sha256_hw_test_check_vector(&sha256_hw::sha256_x86_shani, input, expected);
    }
#elif (defined(__aarch64__) || defined(_M_ARM64)) && SHA256_HW_ARM64_ENABLED
    if (sha256_hw::cpu_supports_arm64_sha2()) {
        sha256_hw_test_check_vector(&sha256_hw::sha256_arm64_sha2, input, expected);
    }
#endif
}

std::vector<uint8_t> sha256_hw_test_seed(size_t size, uint8_t tag) {
    std::vector<uint8_t> seed(size);
    for (size_t i = 0; i < size; ++i) {
        seed[i] = static_cast<uint8_t>((i * 37u + tag * 11u + 5u) & 0xFFu);
    }
    return seed;
}

void sha256_hw_test_hash_prime_equivalence(std::span<const uint8_t> seed, int length,
                                           std::span<const int> bitmask) {
    const integer hw = HashPrimeWithHash(
        seed, length, bitmask, sha256_hw::cached_hash_fn());
    const integer fallback = HashPrimeWithHash(seed, length, bitmask, &sha256_hw::sha256_fallback);
    EXPECT_EQ(hw.to_string(), fallback.to_string());
}

}  // namespace

TEST(Sha256HwTest, NistFips180Vectors) {
    struct Vector {
        std::string input;
        const char* expected;
    };
    const std::vector<Vector> vectors = {
        {"", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"},
        {"abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
        {"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
         "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"},
        {std::string(1000, 'a'), "41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3"},
    };

    for (const Vector& vector : vectors) {
        const std::vector<uint8_t> input(vector.input.begin(), vector.input.end());
        sha256_hw_test_check_vector(&sha256_hw::sha256, input, vector.expected);
        sha256_hw_test_check_vector(&sha256_hw::sha256_fallback, input, vector.expected);
        sha256_hw_test_check_direct(input, vector.expected);
    }
}

TEST(Sha256HwTest, MatchesPicosha2AcrossEdgeLengths) {
    const size_t lengths[] = {0, 1, 32, 33, 55, 56, 63, 64, 65, 119, 120, 128, 200, 1000};
    for (size_t len : lengths) {
        SCOPED_TRACE(::testing::Message() << "len = " << len);
        std::vector<uint8_t> input(len);
        for (size_t i = 0; i < len; ++i) {
            input[i] = static_cast<uint8_t>((i * 73u + 19u) & 0xFFu);
        }

        sha256_hw_test_digest expected{};
        picosha2::hash256(input.begin(), input.end(), expected.begin(), expected.end());

        sha256_hw_test_digest out{};
        sha256_hw::sha256(input.data(), input.size(), out.data());
        EXPECT_EQ(out, expected);

        out.fill(0);
        sha256_hw::sha256_fallback(input.data(), input.size(), out.data());
        EXPECT_EQ(out, expected);

        out.fill(0);
        const std::span<const uint8_t> input_span(input.data(), input.size());
        const std::span<uint8_t, sha256_hw::kDigestSize> out_span(out);
        sha256_hw::sha256(input_span, out_span);
        EXPECT_EQ(out, expected);

        if (len == 0) {
            out.fill(0);
            sha256_hw::sha256(nullptr, 0, out.data());
            EXPECT_EQ(out, expected);
            out.fill(0);
            sha256_hw::sha256_fallback(nullptr, 0, out.data());
            EXPECT_EQ(out, expected);
        }

#if defined(__x86_64__) || defined(_M_X64)
        if (sha256_hw::cpu_supports_x86_shani()) {
            out.fill(0);
            sha256_hw::sha256_x86_shani(input.data(), input.size(), out.data());
            EXPECT_EQ(out, expected);
            if (len == 0) {
                out.fill(0);
                sha256_hw::sha256_x86_shani(nullptr, 0, out.data());
                EXPECT_EQ(out, expected);
            }
        }
#elif (defined(__aarch64__) || defined(_M_ARM64)) && SHA256_HW_ARM64_ENABLED
        if (sha256_hw::cpu_supports_arm64_sha2()) {
            out.fill(0);
            sha256_hw::sha256_arm64_sha2(input.data(), input.size(), out.data());
            EXPECT_EQ(out, expected);
            if (len == 0) {
                out.fill(0);
                sha256_hw::sha256_arm64_sha2(nullptr, 0, out.data());
                EXPECT_EQ(out, expected);
            }
        }
#endif
    }
}

TEST(Sha256HwTest, HashPrimeWithHashMatchesFallback) {
    const std::array<int, 1> get_b_bitmask{B_bits - 1};
    for (uint8_t tag = 0; tag < 3; ++tag) {
        SCOPED_TRACE(::testing::Message() << "GetB seed tag = " << static_cast<int>(tag));
        const std::vector<uint8_t> seed = sha256_hw_test_seed(200, tag);
        sha256_hw_test_hash_prime_equivalence(
            std::span<const uint8_t>(seed.data(), seed.size()),
            B_bits,
            std::span<const int>(get_b_bitmask.data(), get_b_bitmask.size()));
    }

    const std::array<int, 4> discriminant_bitmask{0, 1, 2, 1023};
    for (uint8_t tag = 0; tag < 3; ++tag) {
        SCOPED_TRACE(::testing::Message()
                     << "CreateDiscriminant seed tag = " << static_cast<int>(tag));
        const std::vector<uint8_t> seed = sha256_hw_test_seed(32, tag);
        sha256_hw_test_hash_prime_equivalence(
            std::span<const uint8_t>(seed.data(), seed.size()),
            1024,
            std::span<const int>(discriminant_bitmask.data(), discriminant_bitmask.size()));
    }
}

TEST(Sha256HwTest, MatchesFallbackUnalignedSweep) {
    std::array<uint8_t, 16 + 256> buffer{};
    uint32_t state = 0x9e3779b9u;
    for (size_t i = 0; i < buffer.size(); ++i) {
        state = state * 1664525u + 1013904223u;
        buffer[i] = static_cast<uint8_t>(state >> 24);
    }

    for (size_t offset = 0; offset <= 15; ++offset) {
        for (size_t len = 0; len <= 256; ++len) {
            SCOPED_TRACE(::testing::Message() << "offset = " << offset << ", len = " << len);
            const uint8_t* data = buffer.data() + offset;

            sha256_hw_test_digest expected{};
            sha256_hw::sha256_fallback(data, len, expected.data());

            sha256_hw_test_digest dispatched{};
            sha256_hw::sha256(data, len, dispatched.data());
            EXPECT_EQ(dispatched, expected);

#if defined(__x86_64__) || defined(_M_X64)
            if (sha256_hw::cpu_supports_x86_shani()) {
                sha256_hw_test_digest direct{};
                sha256_hw::sha256_x86_shani(data, len, direct.data());
                EXPECT_EQ(direct, expected);
            }
#elif (defined(__aarch64__) || defined(_M_ARM64)) && SHA256_HW_ARM64_ENABLED
            if (sha256_hw::cpu_supports_arm64_sha2()) {
                sha256_hw_test_digest direct{};
                sha256_hw::sha256_arm64_sha2(data, len, direct.data());
                EXPECT_EQ(direct, expected);
            }
#endif
        }
    }
}

TEST(Sha256HwTest, HardwareDetectionMatchesDispatch) {
#if defined(__x86_64__) || defined(_M_X64)
    EXPECT_EQ(sha256_hw::hw_accelerated(), sha256_hw::cpu_supports_x86_shani());
#elif (defined(__aarch64__) || defined(_M_ARM64)) && SHA256_HW_ARM64_ENABLED
    EXPECT_EQ(sha256_hw::hw_accelerated(), sha256_hw::cpu_supports_arm64_sha2());
#else
    EXPECT_FALSE(sha256_hw::hw_accelerated());
#endif
}
