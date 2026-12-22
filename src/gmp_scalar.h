#ifndef CHIAVDF_GMP_SCALAR_H
#define CHIAVDF_GMP_SCALAR_H

#include <gmp.h>
#include <limits>
#include <type_traits>

namespace chiavdf {

// GMP's scalar parameters are long, which is 32 bits on Windows. The gmp_*_word
// functions below take 64-bit words on every platform.
using gmp_signed_scalar = long;
using gmp_unsigned_scalar = unsigned long;

// A machine word as a read-only GMP integer, without an allocation or a copy.
// mpz_mul, mpz_addmul and mpz_submul hand a one-limb operand to the same
// single-limb routines as the scalar functions, but take longer to get there:
// class-group squaring is about 4% slower with it on Apple Silicon.
class gmp_word_view {
public:
    template<class T, std::enable_if_t<std::is_integral_v<T>, int> = 0>
    explicit gmp_word_view(T word)
        : limb(magnitude(word)), value MPZ_ROINIT_N(&limb, sign(word)) {
        static_assert(sizeof(T) <= sizeof(mp_limb_t), "the word must fit in one limb");
    }
    gmp_word_view(const gmp_word_view&) = delete;
    gmp_word_view& operator=(const gmp_word_view&) = delete;

    operator mpz_srcptr() const { return value; }

private:
    template<class T> static mp_limb_t magnitude(T word) {
        if constexpr (std::is_signed_v<T>) {
            if (word < 0) return mp_limb_t(0) - static_cast<mp_limb_t>(word);
        }
        return static_cast<mp_limb_t>(word);
    }
    template<class T> static int sign(T word) {
        if constexpr (std::is_signed_v<T>) {
            if (word < 0) return -1;
        }
        return word != 0;
    }

    mp_limb_t limb;
    mpz_t value;
};

// Whether GMP's scalar functions take every value of T.
template<class T>
inline constexpr bool fits_gmp_scalar = sizeof(T) <= sizeof(long);

// out = in * word
template<class T>
inline void gmp_mul_word(mpz_ptr out, mpz_srcptr in, T word) {
    if constexpr (!fits_gmp_scalar<T>) {
        mpz_mul(out, in, gmp_word_view(word));
    } else if constexpr (std::is_signed_v<T>) {
        mpz_mul_si(out, in, word);
    } else {
        mpz_mul_ui(out, in, word);
    }
}

// out += in * word
template<class T>
inline void gmp_addmul_word(mpz_ptr out, mpz_srcptr in, T word) {
    if constexpr (!fits_gmp_scalar<T>) {
        mpz_addmul(out, in, gmp_word_view(word));
    } else {
        if constexpr (std::is_signed_v<T>) {
            if (word < 0) {
                mpz_submul_ui(out, in, 0UL - static_cast<unsigned long>(word));
                return;
            }
        }
        mpz_addmul_ui(out, in, static_cast<unsigned long>(word));
    }
}

// out -= in * word
template<class T>
inline void gmp_submul_word(mpz_ptr out, mpz_srcptr in, T word) {
    static_assert(std::is_unsigned_v<T>, "use gmp_addmul_word for signed words");
    if constexpr (!fits_gmp_scalar<T>) {
        mpz_submul(out, in, gmp_word_view(word));
    } else {
        mpz_submul_ui(out, in, word);
    }
}

template<class To, class From>
constexpr To checked_gmp_scalar(From value) {
    static_assert(std::is_integral_v<To> && std::is_integral_v<From>,
                  "GMP scalar arguments must be integral");
    static_assert(!std::is_signed_v<From> || std::is_signed_v<To>,
                  "GMP scalar parameter cannot represent negative source values");
    static_assert(std::numeric_limits<From>::digits <= std::numeric_limits<To>::digits,
                  "GMP scalar parameter cannot represent the source type's full range");
    return static_cast<To>(value);
}

template<class T>
inline void checked_mpz_powm_ui(mpz_ptr out, mpz_srcptr base, T exponent, mpz_srcptr modulus) {
    mpz_powm_ui(out, base, checked_gmp_scalar<gmp_unsigned_scalar>(exponent), modulus);
}

template<class T>
inline void checked_mpz_mul_2exp(mpz_ptr out, mpz_srcptr in, T bits) {
    mpz_mul_2exp(out, in, checked_gmp_scalar<mp_bitcnt_t>(bits));
}

template<class T>
inline mp_limb_t checked_mpz_getlimbn(mpz_srcptr in, T index) {
    return mpz_getlimbn(in, checked_gmp_scalar<mp_size_t>(index));
}

template<class T>
inline void checked_mpz_init2(mpz_ptr out, T bits) {
    mpz_init2(out, checked_gmp_scalar<mp_bitcnt_t>(bits));
}

template<class T>
inline void checked_mpz_setbit(mpz_ptr out, T index) {
    mpz_setbit(out, checked_gmp_scalar<mp_bitcnt_t>(index));
}

} // namespace chiavdf

#endif
