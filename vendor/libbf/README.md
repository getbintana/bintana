# libbf

Fabrice Bellard's tiny arbitrary precision floating point library, MIT (see
[`LICENSE`](LICENSE)). It is the arithmetic behind the runtime's `BigFloat`
(`runtime/src/bta_bigfloat.c`): every operation, transcendental ones
included, is correctly rounded in the mode asked for.

`libbf.c` and `libbf.h` are the last version quickjs-ng carried, unchanged:
its commit `1ad19f0` (2025-04-01), the parent of `ad1d1af` ("New BigInt
implementation"), which removed them. They need QuickJS's `cutils.h`, which
`vendor/quickjs` provides, and nothing else.
