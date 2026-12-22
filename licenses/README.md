# Licenses of the libraries in chiavdf's packages

chiavdf itself is under the Apache License 2.0, in `LICENSE`. Its packages also
contain these libraries:

| Directory | Library | Where |
|---|---|---|
| `gmp/` | [GMP](https://gmplib.org/), LGPL v3 or later, or GPL v2 or later | Every package that contains GMP |
| `gcc/` | GCC's `libgcc`, GPL v3 with the GCC Runtime Library Exception | Windows packages |
| `mingw-w64/` | The mingw-w64 runtime | Windows packages |

Every package now ships chiavdf's `LICENSE` and all of these license texts, even
for libraries a given package does not contain.

GMP is built by `scripts/build-fat-gmp.sh`, from the release that
`scripts/gmp-source.sh` names. The x86_64 builds apply
`scripts/gmp-6.3.0-fat-isa.patch`. The Python wheels for Apple Silicon contain
Homebrew's GMP instead.
