//! Rust bindings for Chia's class group verifiable delay function (VDF).
//!
//! Use [`create_discriminant`] to derive a discriminant from a seed, [`prove`]
//! to compute a VDF output and Wesolowski proof, and [`verify_n_wesolowski`]
//! to verify the result. Discriminants are represented by their unsigned,
//! big-endian magnitudes; class group elements use the library's canonical
//! 100-byte serialized form.
//!
//! # Example
//!
//! ```
//! use chiavdf::{create_discriminant, prove, verify_n_wesolowski};
//!
//! let challenge = b"example VDF challenge";
//! let mut discriminant = [0; 128]; // 1024 bits
//! assert!(create_discriminant(challenge, &mut discriminant));
//!
//! // The default class group generator is 0x08 followed by 99 zero bytes.
//! let mut x = [0; 100];
//! x[0] = 0x08;
//! let iterations = 10;
//! let proof = prove(challenge, &x, 1024, iterations).expect("proof generation failed");
//! assert!(verify_n_wesolowski(
//!     &discriminant, &x, &proof, iterations, 0,
//! ));
//! ```

#![allow(non_camel_case_types)]
#![allow(non_snake_case)]
#![allow(dead_code)]
#![allow(non_upper_case_globals)]

extern crate link_cplusplus;

mod bindings {
    include!(concat!(env!("OUT_DIR"), "/bindings.rs"));
}

/// Deterministically derives a negative discriminant from `seed`.
///
/// `seed` must be nonempty. The length of `result` selects the discriminant
/// size in bytes and must be between 1 and 128 inclusive (8 to 1024 bits).
/// On success, `result` contains the discriminant's unsigned, big-endian
/// magnitude, without a sign byte.
///
/// Returns `true` on success, or `false` for invalid inputs or an error in the
/// underlying C++ implementation. Only use the output when this returns `true`.
pub fn create_discriminant(seed: &[u8], result: &mut [u8]) -> bool {
    // SAFETY: The length of each individual array is passed in as to prevent buffer overflows.
    // Exceptions are handled on the C++ side and None is returned if so.
    unsafe {
        bindings::create_discriminant_wrapper(
            seed.as_ptr(),
            seed.len(),
            result.len() * 8,
            result.as_mut_ptr(),
        )
    }
}

/// Verifies a VDF output and an optionally recursive Wesolowski proof.
///
/// # Arguments
///
/// * `discriminant`: unsigned, big-endian magnitude of the negative discriminant,
///   as returned by [`create_discriminant`], occupying 1 to 128 bytes.
/// * `x_s`: initial class group element in canonical 100-byte serialized form.
/// * `proof`: serialized VDF output followed by the proof data. For `recursion`
///   equal to zero, this is the 200-byte blob returned by [`prove`].
/// * `num_iterations`: total number of repeated squarings claimed by the proof.
/// * `recursion`: number of additional proof segments in `proof`. Use zero for
///   proofs produced by [`prove`].
///
/// Returns `true` only if verification succeeds. Returns `false` for an invalid
/// proof, malformed inputs (including an `x_s` length other than 100), a proof
/// length inconsistent with `recursion`, or an error in the C++ implementation.
pub fn verify_n_wesolowski(
    discriminant: &[u8],
    x_s: &[u8],
    proof: &[u8],
    num_iterations: u64,
    recursion: u64,
) -> bool {
    // The C verifier reads one fixed-size serialized form without receiving its length.
    if x_s.len() != 100 {
        return false;
    }
    // SAFETY: x_s has the required fixed length; the other input lengths are passed to C++.
    // Exceptions are handled on the C++ side and false is returned if so.
    unsafe {
        bindings::verify_n_wesolowski_wrapper(
            discriminant.as_ptr(),
            discriminant.len(),
            x_s.as_ptr(),
            proof.as_ptr(),
            proof.len(),
            num_iterations,
            recursion,
        )
    }
}

/// Computes a VDF output and a nonrecursive Wesolowski proof.
///
/// # Arguments
///
/// * `challenge`: nonempty seed used to derive the discriminant, matching the
///   seed supplied to [`create_discriminant`] when preparing to verify.
/// * `x_s`: initial class group element in canonical 100-byte serialized form,
///   valid for the derived discriminant. The default generator is `0x08`
///   followed by 99 zero bytes.
/// * `discriminant_size_bits`: discriminant size, a positive multiple of eight
///   no greater than 1024. For verification, allocate this many bits divided by
///   eight as the output buffer for [`create_discriminant`].
/// * `num_iterations`: number of repeated squarings to perform.
///
/// Returns a 200-byte blob containing the serialized output element followed by
/// the serialized proof element, each 100 bytes. Pass the entire blob to
/// [`verify_n_wesolowski`] with the same initial element and iteration count,
/// and `recursion` set to zero.
///
/// Returns [`None`] for invalid inputs or a failure reported by the underlying
/// C++ prover. This call runs synchronously; its computation and memory usage
/// grow with the iteration count.
pub fn prove(
    challenge: &[u8],
    x_s: &[u8],
    discriminant_size_bits: usize,
    num_iterations: u64,
) -> Option<Vec<u8>> {
    let mut result = Vec::with_capacity(bindings::CHIAVDF_PROOF_RESULT_CAPACITY as usize);
    // SAFETY: The input lengths are passed across the ABI, and the C++ wrapper writes at most
    // `result.capacity()` bytes to the uninitialized Vec allocation. We set its length only after
    // the wrapper reports success and a size that fits the capacity.
    unsafe {
        let result_size = bindings::prove_wrapper(
            challenge.as_ptr(),
            challenge.len(),
            x_s.as_ptr(),
            x_s.len(),
            discriminant_size_bits,
            num_iterations,
            result.as_mut_ptr(),
            result.capacity(),
        );
        if result_size < 0 || result_size as usize > result.capacity() {
            return None;
        }
        result.set_len(result_size as usize);
    }
    Some(result)
}

#[cfg(test)]
mod tests {
    use hex_literal::hex;

    use super::*;

    #[test]
    fn test_create_discriminant() {
        let seeds = [
            hex!("6c3b9aa767f785b537c0"),
            hex!("b10da48cea4c09676b8e"),
            hex!("c51b8a31c98b9fe13065"),
            hex!("5de9bc1bb4cb7a9f9cf9"),
            hex!("22cfaefc92e4edb9b0ae"),
        ];

        let mut discriminants = Vec::new();

        for seed in seeds {
            let mut discriminant = [0; 64];
            assert!(create_discriminant(&seed, &mut discriminant));
            discriminants.push(discriminant);
        }

        // These came from running the Python `create_discriminant` with the same seeds.
        let expected = [
            "9a8eaf9c52d9a5f1db648cdf7bcd04b35cb1ac4f421c978fa61fe1344b97d4199dbff700d24e7cfc0b785e4b8b8023dc49f0e90227f74f54234032ac3381879f",
            "b193cdb02f1c2615a257b98933ee0d24157ac5f8c46774d5d635022e6e6bd3f7372898066c2a40fa211d1df8c45cb95c02e36ef878bc67325473d9c0bb34b047",
            "bb5bd19ae50efe98b5ac56c69453a95e92dc16bb4b2824e73b39b9db0a077fa33fc2e775958af14f675a071bf53f1c22f90ccbd456e2291276951830dba9dcaf",
            "a1e93b8f2e9b0fd3b1325fbe40601f55e2afbdc6161409c0aff8737b7213d7d71cab21ffc83a0b6d5bdeee2fdcbbb34fbc8fc0b439915075afa9ffac8bb1b337",
            "f2a10f70148fb30e4a16c4eda44cc0f9917cb9c2d460926d59a408318472e2cfd597193aa58e1fdccc6ae6a4d85bc9b27f77567ebe94fcedbf530a60ff709fd7",
        ];

        for i in 0..5 {
            assert_eq!(
                hex::encode(discriminants[i]),
                expected[i],
                "Discriminant {} does not match (seed is {})",
                i,
                hex::encode(seeds[i])
            );
        }
    }

    #[test]
    fn test_verify_n_wesolowski() {
        let genesis_challenge =
            hex!("ccd5bb71183532bff220ba46c268991a3ff07eb358e8255a65c30a2dce0e5fbb");

        let mut default_el = [0; 100];
        default_el[0] = 0x08;

        let mut disc = [0; 128];
        assert!(create_discriminant(&genesis_challenge, &mut disc));
        let proof = prove(&genesis_challenge, &default_el, 1024, 231).unwrap();
        let valid = verify_n_wesolowski(&disc, &default_el, &proof, 231, 0);
        assert!(valid);
    }
}
