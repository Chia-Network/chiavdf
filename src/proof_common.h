#ifndef PROOF_COMMON_H
#define PROOF_COMMON_H
#include "Reducer.h"
#include "bqfc.c"
#include "sha256_hw.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <span>
#include <stdexcept>

const int B_bits = 264;
const int B_bytes = (B_bits + 7) / 8;

// Generates a random pseudoprime using the hash and check method:
// Randomly chooses x with bit-length `length`, then applies a mask
//   (for b in bitmask) { x |= (1 << b) }.
// Then return x if it is a pseudoprime, otherwise repeat.
inline integer HashPrimeWithHash(std::span<const uint8_t> seed, int length,
                                 std::span<const int> bitmask, sha256_hw::HashFn hash_fn) {
    assert (length % 8 == 0);
    std::array<uint8_t, sha256_hw::kDigestSize> hash{};
    std::array<uint8_t, BQFC_MAX_D_BITS / 8> blob{};
    std::vector<uint8_t> sprout(seed.begin(), seed.end());

    while (true) {  // While prime is not found
        size_t blob_size = 0;
        while (blob_size * 8 < static_cast<size_t>(length)) {
            // Increment sprout by 1
            for (size_t i = sprout.size(); i > 0; --i) {
                sprout[i - 1]++;
                if (sprout[i - 1])
                    break;
            }
            hash_fn(sprout.data(), sprout.size(), hash.data());
            const size_t bytes_to_append = std::min(hash.size(), static_cast<size_t>(length / 8) - blob_size);
            std::copy_n(hash.begin(), bytes_to_append, blob.begin() + blob_size);
            blob_size += bytes_to_append;
        }

        assert (blob_size * 8 == static_cast<size_t>(length));
        integer p(blob.data(), blob_size);  // p = 7 (mod 8), 2^1023 <= p < 2^1024
        for (int b: bitmask)
            p.set_bit(b, true);
        // Force the number to be odd
        p.set_bit(0, true);
        if (p.prime())
            return p;
    }
}

integer HashPrime(std::span<const uint8_t> seed, int length, std::span<const int> bitmask) {
    return HashPrimeWithHash(
        seed, length, bitmask, static_cast<sha256_hw::HashFn>(&sha256_hw::sha256));
}

inline void SerializeForm(form& y, int d_bits, std::span<uint8_t> output) {
    if (output.size() != BQFC_FORM_SIZE) {
        throw std::invalid_argument("serialized form output must have BQFC_FORM_SIZE bytes");
    }
    y.reduce();
    bqfc_serialize(output.data(), y.a.impl, y.b.impl, d_bits);
}

inline std::vector<unsigned char> SerializeForm(form& y, int d_bits) {
    std::vector<unsigned char> res(BQFC_FORM_SIZE);
    SerializeForm(y, d_bits, std::span<uint8_t>(res.data(), res.size()));
    return res;
}

form DeserializeForm(const integer &D, const uint8_t *bytes, size_t size,
                     bool strict = false)
{
    integer a, b;
    if (bqfc_deserialize(a.impl, b.impl, D.impl, bytes, size, D.num_bits(), strict)) {
        throw std::runtime_error("Deserializing compressed form failed");
    }
    form f = form::from_abd(a, b, D);
    if (!f.is_reduced()) {
        throw std::runtime_error("Form is not reduced");
    }
    return f;
}

integer FastPow(uint64_t a, uint64_t b, integer& c) {
    integer res, a1 = integer::from_uint64(a), exponent = integer::from_uint64(b);
    if (mpz_sgn(c.impl) == 0) {
        throw std::runtime_error("Division by 0");
    }
    mpz_powm(res.impl, a1.impl, exponent.impl, c.impl);
    return res;
}

integer GetB(const integer& D, form &x, form& y) {
    int d_bits = D.num_bits();
    std::array<uint8_t, 2 * BQFC_FORM_SIZE> serialization{};
    SerializeForm(x, d_bits, std::span<uint8_t>(serialization.data(), BQFC_FORM_SIZE));
    SerializeForm(y, d_bits, std::span<uint8_t>(serialization.data() + BQFC_FORM_SIZE, BQFC_FORM_SIZE));
    const std::array<int, 1> bitmask{B_bits - 1};
    return HashPrime(serialization, B_bits, bitmask);
}

class PulmarkReducer {
    ClassGroupContext *t;
    Reducer *reducer;

  public:
    PulmarkReducer() {
        t=new ClassGroupContext(4096);
        reducer=new Reducer(*t);
    }

    ~PulmarkReducer() {
        delete(reducer);
        delete(t);
    }

    void reduce(form &f) {
        mpz_set(t->a, f.a.impl);
        mpz_set(t->b, f.b.impl);
        mpz_set(t->c, f.c.impl);

        reducer->run();

        mpz_set(f.a.impl, t->a);
        mpz_set(f.b.impl, t->b);
        mpz_set(f.c.impl, t->c);
    }
};

// x^n, one bit at a time, left to right. Exponent 0 is the identity. GMP
// reports that zero has bit length 1, so a length check alone would reduce
// the input instead of returning the identity.
//
// Header checks use FastPowFormNucompPair. Proof construction calls this with
// 2^k and bucket indexes below 2^k, where k is under 40 on every prover path.
form FastPowFormNucomp(form x, integer &D, integer num_iterations, integer &L, PulmarkReducer& reducer)
{
    if (mpz_sgn(num_iterations.impl) < 0) {
        throw std::invalid_argument("FastPowFormNucomp exponent must be non-negative");
    }
    if (!mpz_sgn(num_iterations.impl)) {
        return form::identity(D);
    }
    const int max_size = -D.impl->_mp_size / 2;
    auto reduce_if_large = [&](form& f) {
        if (f.a.impl->_mp_size > max_size) {
            reducer.reduce(f);
        }
    };
    form res = x;
    for (int index = num_iterations.num_bits() - 2; index >= 0; --index) {
        nudupl_form(res, res, D, L);
        reduce_if_large(res);
        if (num_iterations.get_bit(index)) {
            nucomp_form(res, res, x, D, L);
            reduce_if_large(res);
        }
    }
    reducer.reduce(res);
    return res;
}

// x^a * y^b in one left-to-right walk, two bits of each exponent per step.
// The result is normalized the same way form operator* normalizes the old
// two-walk product. Both exponents zero returns the identity.
form FastPowFormNucompPair(const form& x, integer a, const form& y, integer b, integer& D, integer& L, PulmarkReducer& reducer)
{
    if (mpz_sgn(a.impl) < 0 || mpz_sgn(b.impl) < 0) {
        throw std::invalid_argument("FastPowFormNucompPair exponent must be non-negative");
    }
    if (!mpz_sgn(a.impl) && !mpz_sgn(b.impl)) {
        return form::identity(D);
    }
    const int max_size = -D.impl->_mp_size / 2;
    auto reduce_if_large = [&](form& value) {
        if (value.a.impl->_mp_size > max_size) {
            reducer.reduce(value);
        }
    };

    // table[i][j] = x^i * y^j. Slot [0][0] is never read: the leading digit
    // holds the top bit of the longer exponent, and a zero digit skips the multiply.
    form table[4][4];
    table[1][0] = x;
    table[0][1] = y;
    for (int i = 2; i < 4; ++i) {
        nucomp_form(table[i][0], table[i - 1][0], x, D, L);
        reduce_if_large(table[i][0]);
        nucomp_form(table[0][i], table[0][i - 1], y, D, L);
        reduce_if_large(table[0][i]);
    }
    for (int i = 1; i < 4; ++i) {
        for (int j = 1; j < 4; ++j) {
            nucomp_form(table[i][j], table[i][0], table[0][j], D, L);
            reduce_if_large(table[i][j]);
        }
    }

    int index = std::max(a.num_bits(), b.num_bits()) - 1;
    unsigned da = 0;
    unsigned db = 0;
    auto take_digits = [&](int count) {
        da = 0;
        db = 0;
        for (int step = 0; step < count; ++step, --index) {
            da = (da << 1) | static_cast<unsigned>(a.get_bit(index));
            db = (db << 1) | static_cast<unsigned>(b.get_bit(index));
        }
    };

    take_digits(index % 2 + 1);
    form res = table[da][db];
    while (index >= 0) {
        nudupl_form(res, res, D, L);
        reduce_if_large(res);
        nudupl_form(res, res, D, L);
        reduce_if_large(res);
        take_digits(2);
        if (da | db) {
            nucomp_form(res, res, table[da][db], D, L);
            reduce_if_large(res);
        }
    }
    reducer.reduce(res);
    res.reduce();
    return res;
}

# endif // PROOF_COMMON_H
