# The A11 GPU's shader instruction set (G10)

The groundwork for a Mesa compiler backend for the A11's GPU (Apple G10,
`applegpu_g10p`). Phase 4 of `docs/GPU.md`. Status: **instruction lengths
known for every instruction in our corpus; operand fields partly known.**

## Method: Apple's compiler as the oracle

Xcode's Metal toolchain compiles for the A11 offline
(`scripts/host/g10-compile.py`, `applegpu-nt -arch applegpu_g10p`), and also
for the A12 (`applegpu_g11p`), A13 (`_g12p`) and M1 (`_g13g`). Dougall
Johnson's `applegpu` (`dougallj/applegpu`, BSD-3-Clause, commit `28dd804`,
fetched to `.cache/applegpu/`) disassembles the M1's instruction set (G13),
and it also decodes almost all **A12** code: the A12 is G13's encoding
already, while the A13 matches the M1 outright.

The A12 code has the **same structure** as the A11 code, instruction for
instruction (the same scheduling, the same explicit address arithmetic, the
same end-of-program word `08 01`), so each A11 instruction can be read
against its decoded A12 twin. `tools/re/g10isa.py` does that for every
kernel of the corpus (`tools/re/g10-corpus/*.metal`: functions `k_*`, each
isolating one operation), caching compilations in `.cache/g10isa/`.

This replaces the statistical approach of iPhOmarchy's notes
(`A11-GPU-G10P-ISA.md`: a uniform 6-byte instruction, the G13 header), which
had no compiler output to check against; their header finding (destination
register in bits 10-15) holds, the fixed 6-byte size does not (wait is 2
bytes, special-register reads and uniform moves 4, loads and stores 8).

## Program layout

A compute kernel is two programs: a **preamble** at offset 0 (everything
uniform across threads: loads through uniforms, stores into uniform
registers), padded with `08 00` (trap) to 64 bytes, then the **main
program** at `0x40`. Both end with `08 01` (stop; the M1's is `88 00`).
Kernels without a thread index have all their work in the preamble.

## Lengths

From the corpus (71 kernels, every one tiles exactly from its first byte to
its last `08 01`), by first byte `op`:

| First byte | Instructions | Bytes |
|---|---|---|
| `x5` | memory: `05` device/threadgroup load (`85`: 16-bit), `45` store, `15` atomic | 8 |
| `x2`, bit 4 clear | `02`/`42`/`c2` moves between registers and uniforms; `62`/`e2`/`a2` special registers (`get_sr`) | 4 |
| `12`/`92`, `52`/`d2` | immediate to register: bit 6 = 32-bit immediate | 4 / 6 |
| `xa` | fp32, operation in bits 7:4: `0` single-operand (rcp, rsqrt, exp2, log2, floor, sin parts), `4` fmul, `8` fadd, `c` fma, `1`/`3`/`7`/`f` compare-select | 4, 6, 6, 8, 8 |
| `46`, `86` | fp16 fmul, fadd | 6 |
| `26` | push_exec | 6 |
| `xe` | integer and control: `0e` iadd, `4e` isub, `8e` imul/imad, `7e` bit ops, `2e` bfi, `6e` bfeil, `ee` asr, `3e` popcount/bitrev/ffs, `be` convert, `1e` icmpsel / if, `9e` while, `de` pop_exec | 6, or 8 when bit 7 of byte 5 is set; `1e` with a destination (icmpsel) always 8 |
| `20`, `00 c0` | jmp_exec_none, jmp_exec_any (bytes identical to the A12's) | 6 |
| `21`, `61` | iter (varyings; identical to the A12's) | 4 |
| `0f` | texture sample/read (identical to the A12's) | 6 |
| `38`, `08`, `0d` | wait, stop (`08 01`) / trap (`08 00`), threadgroup barrier | 2 |

Apple's own precompiled driver kernels (`ds.g10p`, 94 objects, mostly
vertex, fragment and end-of-tile programs) still hit first bytes the
compute corpus does not have: `d6` (72 kernels), `16`, `41`, `01`, `81`,
`94`. The next corpus step is render pipelines.

## Header

The first 16-bit word (little-endian) of an ALU instruction: operation
class in bits 3:0 (`a` fp32, `6` fp16, `e` integer), the operation in bits
7:4, the destination type in bits 9:8 (`3` for fp32, `2` for integer
results) and the destination register in bits 15:10, counted in 16-bit
halves (`0a 0b` writes r1, `8a 13` r2).

## Examples (A12 decoded by applegpu, A11 below)

```
device_load 0, i32, xy, r0_r1, u2_u3, 0      05 01 04 0d 00 d4 32 00
                                             05 01 04 0d 00 c4 32 00
fadd32 r0, r1, r0                            2a 81 c2 02 2c 00
                                             8a 03 c2 c0 24 00
fmul32 r0, r1, r0                            1a 81 c2 02 2c 00
                                             4a 03 c2 c0 24 00
iadd r0, r1, r0                              0e 01 c2 02 2c 00 00 00
                                             0e 02 c2 c0 15 00
mov r0, u4                                   7e 01 88 09 80 00
                                             42 00 08 00
uniform_store r0 -> u8                       c5 00 80 39 00 80 30 00
                                             42 08 40 10
mov_imm r0, 1                                62 01 01 00 00 00
                                             52 00 01 00 00 00
get_sr r1, thread_position_in_grid.x         72 05 10 04   (M1)
                                             e2 04 10 04
```

Single-operand fp32 operations differ only in the fourth byte: rcp `44`,
rsqrt `4c`, exp2 `6c`, log2 `64`, floor `04`, sin parts `54`/`74`. Bit
operations differ in the fifth byte (and `87`, xor `67`, or `e7`), as do the
compare-select conditions (umin `0f`, umax `17`, imin `2f`).

## Next

1. Render pipelines in the corpus (vertex and fragment programs:
   varyings, discard, blending, tile loads and stores): the opcodes of
   Apple's driver kernels.
2. Operand fields: register numbers, uniforms, immediates and modifiers
   (negate, abs, saturate, discard/cache hints), by varying one operand at a
   time.
3. A G10 disassembler (applegpu-style descriptor table), then an encoder in
   Mesa (starting from the AGX backend, `src/asahi/compiler`).
