# The A11 GPU's shader instruction set (G10)

The groundwork for a Mesa compiler backend for the A11's GPU (Apple G10,
`applegpu_g10p`). Phase 4 of `docs/GPU.md`.

**Status (2026-12-07):** this file is the notebook of the instruction set,
written from 2026-11-23 to 2026-11-28 (Apple's compiler has run on the Mac
since 2026-11-18, `scripts/host/g10-compile.py`). Each encoding was derived
offline from what Apple's compiler emits for our own Metal sources (the
method below), then used by x-droid's compiler (Mesa `src/xdroid/compiler`,
`mesa/patches/0001` onwards, `docs/MESA-G10.md`) and so run on the phone's
GPU. Sections keep their dates; later findings are added as dated notes at
the item they concern.

- **Known:** the length of every instruction in the corpus and in Apple's
  precompiled driver shaders; the operand fields of the ALU, move, memory
  and control-flow instructions; registers up to r127; spills; vertex
  outputs and varying reads; texture samples and reads; tile stores and
  reads (in full in `docs/G10-TILE-STORES.md`); discard, depth output and
  derivatives.
- **Confirmed on the phone:** our compiler's code for all of the above
  except spills runs on the A11. Compute: all 74 test kernels matched on
  the GPU on 2026-11-23, and all 86 through the gallium driver the same
  day. Graphics: the lab's four renders are pixel-identical to Apple's
  shaders (2026-11-23), and with the driver the phone passes dEQP-GLES2
  (17051 cases) and dEQP-GLES3 (44570 cases) with no failure (2026-11-28,
  Mesa `0111`-`0116`).
- **Found wrong on the phone and corrected here**, each at its item: the
  execution-mask counter is all of r0 (Mesa `0004`); the 6-byte iadd has
  no immediate bits 7:6 (`0004`); the `x2` register move is not a copy
  (`0006`); a flat varying read writes three registers (`0029`); the
  discard flag is a sample mask (`0043`); the long form's `10` ends the
  helper invocations (`0066`); the interpolator's fp16 rounding (`0019`).
  Found wrong offline: the compare-select immediate bits (`0015`).
- **Overtaken inside this file:** some rows of the lengths table carry the
  first reading of 2026-11-23 (`21`/`61`, `89`, `11`, `41`, `71`); notes at
  the table say what they turned out to be.
- **Still open:** scratch memory for spills on the driver's side (the
  driver refuses programs that spill); what `08 00` does; which of the two
  texture forms Apple picks for 2D; the `ae` instruction and the bits listed
  under "Coverage"; masks, asr and the 6-byte imul above r31; register
  fields above r31 for tile stores and reads.

**Tools** (all in `tools/re`, one line each in `tools/re/README.md`):

| Tool | What it does |
|---|---|
| `g10-corpus/*.metal` | the corpus: compute kernels `k_*` and render pipelines `fs_*`, each isolating one operation |
| `g10isa.py` | compiles the corpus for the A11 and the A12 and prints both side by side; `g10_len()`, the length of an instruction |
| `g10fields.py` | finds operand fields by pairing A11 and A12 instructions |
| `g10spec.py` | the field table per instruction class and what it does not cover yet |
| `g10dis.py` | the disassembler |
| `g10enc.py` | the reference encoder and parser, with a round trip |
| `g10emu.py` | the emulator: compute kernels, vertex and fragment programs, SIMD groups with the execution-mask stack, a texture model, tile stores and reads |
| `g10test.py` | 92 compute kernels, each compiled by Apple and by x-droid's compiler, run in the emulator and checked against the same body as host C |
| `g10gfx.py` | the same for render pipelines: 58 pipelines, and 12 more with several colour attachments (`--mrt`) |
| `ds.py`, `fbs.py` | readers for Apple's precompiled driver shaders (`ds.g10p`) and the metadata of compiled objects |

`g10fields.py` was last changed on 2026-11-23 and holds the fields known
that day. `g10spec.py`, `g10dis.py` and `g10enc.py` were brought up to the
notes of this document on 2026-12-07 (instruction names, the operand bits
of the compare-selects and of the long iadd/isub); `g10spec.py`'s field
table itself is still that of 2026-11-23. `g10isa.py`'s length function,
the emulator and `g10gfx.py` were kept up to 2026-11-28, `g10test.py` to
2026-11-24. The complete packer is the one in Mesa
(`src/xdroid/compiler/xd_pack.c`).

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

`g10_len()` in `tools/re/g10isa.py`, by first byte `op`. **Validated:** all
97 corpus programs (compute kernels, vertex and fragment programs) and **all
94 of Apple's precompiled driver kernels** (`ds.g10p`, 984 380 bytes: clear,
blit, end-of-tile and background programs, three of them 176-318 KiB) tile
exactly, every program from its first byte to its final `08 01`.

| First byte | Instructions | Bytes |
|---|---|---|
| `x5` | memory: `05` device/threadgroup load (`85`: 16-bit), `45` store, `15` atomic | 8 |
| `x2`, bit 4 clear | `02`/`42`/`c2` moves between registers and uniforms; `62`/`e2`/`a2` special registers (`get_sr`) | 4 |
| `12`/`92`, `52`/`d2` | immediate to register: bit 6 = 32-bit immediate | 4 / 6 |
| `xa` | fp32, operation in bits 7:4: `0` single-operand (rcp, rsqrt, exp2, log2, floor, sin parts), `4` fmul, `8` fadd, `c` fma, others (`1`/`3`/`7`/`f`, ...) compare-select | 4, 6, 6, 8, 8 |
| `x6` except `26` | fp16, the same pattern (`46` fmul, `86` fadd seen in the corpus; `16`, `d6`, ... in Apple's kernels) | 4, 6, 6, 8, 8 |
| `26` | push_exec | 6 |
| `xe` | integer and control: `0e` iadd, `4e` isub, `8e` imul/imad, `7e` bit ops, `2e` bfi, `6e` bfeil, `ee` asr, `3e` popcount/bitrev/ffs, `be` convert, `9e` while, `de` pop_exec | 6, or 8 when bit 7 of byte 5 is set |
| `1e` | destination type 1 or 3 (bits 9:8): icmpsel; 0 or 2: if | 8; 6 (or 8 with the long flag) |
| `20`, `00 c0` | jmp_exec_none, jmp_exec_any (bytes identical to the A12's) | 6 |
| `21`, `61` | iter (varyings), as on the A12 | 4 |
| `51` | varying load (ldcf), as on the A12: bit 7 of byte 3 = long form | 4 / 8 |
| `01`, `81` | vertex output store, as on the A12 | 4 |
| `0f`; `81`/`83`/`87` `c0 .. .. 00 20` | texture sample/read, as on the A12; texture loads (channel mask in the low bits) | 6 |
| `09`, `89` | st_tile (as on the A12), tile load | 8 |
| `79` | tile read: `79 02 00 00 00 00 fa ff` the four channels as fp32 into r0-r3, `f8 ff` as halves into r0l-r1h (Apple's `[[color(0)]]`; checked on the GPU for blending, 2026-11-23). Byte 1 is the first register as a header's destination, as st_tile's: with control flow (r0 the mask counter) Apple reads into r5, `79 2a`, and stores from there, `09 2a` | 8 |
| `48`, `58` | wait_pix, signal_pix, as on the A12 | 4 |
| `11`, `c1` | fragment coordinate input, discard | 4 |
| `41` | before the final stop of driver kernels (`41 01 00 80`) | 4 |
| `71` | condition before push_exec (driver kernels) | 6 |
| `38`, `08`, `0d` | wait, stop (`08 01`) / trap (`08 00`), threadgroup barrier | 2 |

Rows marked "as on the A12" are byte-identical to the A12's encoding of the
same instruction (applegpu names them), so most of the fragment pipeline
(varyings, textures, tile stores, pixel ordering) is G13-compatible already;
the ALU, move and memory encodings are the A11's own.

**Notes on the table (2026-12-07).** The rows above are the first reading
of 2026-11-23. Later work, in this file and elsewhere, settled these:

- `21`/`61` are the **texture sample and read** (`a1` with bit 7 for 3D
  and arrays), 6 bytes, or 10 in the long form ("Textures" below, Mesa
  `0010`). They are not the A12's iter. `g10_len()` has had them so since
  2026-11-23, and has had no `0f` entry since then.
- `51` is the perspective varying read, `11` the read without perspective
  (noperspective varyings, z and w) and `91` the flat read, each 4 or 8
  bytes ("Graphics I/O" below). `11` is not a coordinate input: x and y
  come from sr80/sr81.
- `89` is a **tile store**, not a load: bit 7 of byte 0 is the lowest bit
  of the store's 4-bit format. The tile reads are `79`/`f9`. `59` (8
  bytes) stands before Apple's sample loops in multisampled programs.
  `docs/G10-TILE-STORES.md` (2026-11-28) has every field; `g10_len()` knows
  all of them.
- `41` with `fe RR 23` is the fragment's **depth output** ("Depth output"
  below; on the phone with Mesa `0081` and `0084`). What `41 01 00 80`
  does before the stop of Apple's driver shaders is still not known.
- `71` is the **end-of-tile store**, not a condition: it emits the tile
  through the pixel back end (`docs/GPU.md`, "the end-of-tile PBE store",
  2026-11-21). Its form is `71 R (I << 4) (K << 4 | 1) 00 74`, I the
  descriptor slot (`docs/G10-GLES3-FACTS.md` section 3,
  `docs/G10-CAPTURES-SET4.md` section 2). The driver emits it since Mesa
  `0092`; K was measured on the phone (Mesa `0094`, `0095`).
- "As on the A12" holds against the A12. The M1 differs for some of these
  rows (its texture sample is `31`/`71`, and applegpu decodes neither the
  A12's nor the A11's varying instructions, see "Graphics I/O" and
  "Textures"), so "G13-compatible" is too strong for varyings and textures.
- `tools/re/g10dis.py` printed the first names for these until 2026-12-07
  (`ld_tile` for `89`, `frag_coord` for `11`, `end_prep` for `41`, `cond`
  for `71`, the A12's `iter` for `21`/`61`). It now prints `st_tile` for
  `09`/`89`, `ld_tile` for `79`/`f9`, `ldcf_noperspective` and `ldcf_flat`
  for `11` and `91`, `depth_out` for `41 fe RR 23` (`op41` for the form
  that is not known), `st_eot` for `71`, and `texture_sample` /
  `texture_read` with raw operand bytes for `21`/`61`.

## Operand fields

`tools/re/g10fields.py` pairs A11 and A12 instructions (A12 fields decoded
by applegpu; pairs matched by opcode and, where the two compilers schedule
differently, by destination register) and searches the A11 bits for each
A12 field. Bit 0 is the first byte's lowest bit.

**Header** (first 16 bits): operation class in bits 3:0 (`a` fp32, `6`
fp16, `e` integer), the operation in bits 7:4, the destination type in bits
9:8 (3 = 32-bit result, 2 = 16-bit), the destination register **D in bits
15:10**, counted in 16-bit halves (`0a 0b` writes r1, `8a 13` r2).

**Source operands are one byte each:** register in bits 5:0 (16-bit
halves), operand type in bits 7:6 (the A12's type field's low two bits; 0 =
immediate):

| Byte | Bits | Operand |
|---|---|---|
| 2 | 21:16, type 23:22 | A |
| 3 | 29:24, type 31:30 | B |
| 5 | 45:40, type 47:46 | X: third source (8-byte forms) |
| 6 | 53:48, type 55:54 | Y: fourth source (8-byte forms; imadd's C) |

So a register field addresses 64 halves, 32 full-width registers (the M1
encodes more). **Byte 4** holds modifiers: for fp32 add/multiply bit 32 =
A abs, bit 36 = B negate (35:36 the B modifier pair), bit 38 = saturate,
bits 34 and 37 set for 32-bit A and B registers; for compare-select the
condition in bits 37:35 (umin `0f` -> 1, umax `17` -> 2, imin `2f` -> 5).
An 8-bit immediate (fp: Apple's 8-bit float, 3.5 = `0x4c`) keeps its low 6
bits in the operand byte and bits 7:6 in bits 45:44.

**Memory instructions** (`05`/`45`) are the A12's encoding except bit 44
(byte 5 bit 4, set on the A12: `05 01 04 0d 00 d4 32 00` there, `... c4 32
00` here): base uniform pair in byte 2's low nibble and bits 27:24, the
immediate offset in byte 2's high nibble (index 5 -> `54`), the channel
mask and size in bytes 5-6 as applegpu decodes them for the A12.

Confirmed per instruction (all pairs agree): fadd32/fmul32 D, A and B
types, B, Am, Bm; isub D, A; imadd C; icmpsel D, B, X, Y and their types,
cc; convert D, src, mode (bits 19:16), rounding (bit 17). Not yet: fmadd32's
sources (4 pairs only), get_sr's special-register number, memory
operands.

Note (2026-12-07): the three "not yet" items were found the same day
(the sections below; the memory operands are in the emulator,
`tools/re/g10emu.py`, and in "Registers above r31"). The convert's fields
as x-droid's compiler packs them, on the phone since 2026-11-23: mode in
byte 2, source in byte 3, and in byte 4 bit 0 = 32-bit destination, bit 5 =
32-bit source, bit 6 (bit 38) = round to nearest even for integer to
float. The destination size is byte 4 bit 0, not header bit 8: building
the equivalence tests corrected that (`docs/MESA-G10.md`, "Status").

## More fields (2026-11-23)

- **4-byte `x2` class:** bit 4 = immediate, bit 5 = special register, bits
  7:6 = destination type (bit 6 = 32-bit, bit 7 = cache hint; for
  immediates bit 6 also selects the 32-bit form). Destination in byte 1.
  - `get_sr`: special register in byte 2 bits 5:0 plus bit 2 of byte 3
    (sr80 `thread_position_in_grid.x` = `10 04`, sr48 = `30 00`), the M1's
    numbering.
  - moves: source in byte 2 (type 0 = uniform: `c2 00 04 00` = mov r0,
    u2), its half index bits 7:6 in byte 3 bits 3:2 (uniforms up to half
    255: a kernel with 20 buffers reads buffer 16's address with `c2 00
    00 04`; a register source above r31 the same way); bit 4 of byte 3
    set = the destination is a uniform
    (`42 08 40 10` = u4 <- r0). **A register source without that bit is
    not a register copy** (on the phone, 2026-11-23): `42 18 42 00`, meant
    as r12 <- r1, left a wrong value in every kernel that used it. Apple's
    code never copies registers this way (nor at all in the corpus); x-droid's
    compiler copies with `iadd d, s, #0`.
- **fp16 class (`x6`):** the fp32 layout (`xa`) with 16-bit arithmetic:
  fadd16 `86 02 c1 c0 00 00`, fmul16 `46`, fmadd16 `c6`, fcmpsel16
  (`76` = ltn), 8-bit float immediates as in fp32 (`46 02 c0 20 00 00` =
  x * 0.5). The fp32 class takes 16-bit sources (their size bits in byte 4
  clear) and writes a 16-bit result with header bit 8 clear: Apple's
  half <-> float conversions are `fadd32 r0l, r0, -0` (`8a 02 c0 00 04
  20`) and `fadd32 r0, r0h, r0l`. Our fp16 kernels match on the phone.
- **Source types** are the M1's hint field: 1 register, 2 cache, 3
  discard, 0 immediate (counted over all ALU code: type 1 is the most
  common). No uniform type occurs in ALU sources: uniforms always go
  through a move first. An A11 source byte is the low 8 bits of a G13
  source; the G13 size bits live in byte 4, the G13 extension bits (for
  halves above 63) do not exist.
- **fp destination:** bit 8 = 32-bit result, bit 9 = cache hint
  (`4a 01` writes r0 without the hint, `8a 02` a 16-bit result). For
  integer results the size is not in bits 9:8 (not yet found; found the
  same day: byte 4, "Integer sizes" in the next section).
- **fp single-operand** (`0a`, 4 bytes): source in byte 2, the operation in
  byte 3 bits 6:3: floor 0, rcp 8, rsqrt 9, sin_pt_1 a, log2 c, exp2 d,
  sin_pt_2 e.
- **fp immediates** are Apple's 8-bit floats, as on the M1 (sign bit 7,
  exponent 6:4 with bias 3, mantissa 3:0: `0x30` = 1.0, `0x4c` = 3.5,
  `0x50` = 4.0, `0x80` = -0).
- **fma** (`ca`, 8 bytes): the third source in byte 5. **Compare-select**
  (`xa` other selectors, `1e` types 1/3): X in byte 5, Y in byte 6; fp
  conditions in the opcode's bits 7:4, integer ones in bits 37:35 (1 ult,
  2 ugt, 5 slt, as on the M1).
- **Integer:** bit operations' truth table in byte 4 bits 7:4 (and 8, xor 6,
  or e); popcount/bitrev/ffs in the same place (8, 4, c); the shift of
  iadd/isub's B in byte 5 bits 3:0 (`lsl 3` = `03`); imadd's addend in
  byte 6 (long form); convert's mode in byte 2 (f->u32 8, u32->f a,
  s32->f b), its rounding in bit 38.

## Conditions, sizes and the rest (2026-11-23, field probes)

`tools/re/g10-corpus/fields.metal` varies one property at a time.

- **fp compare-select:** the opcode's selector (bits 7:4) is
  `(M1 condition << 1) | 1`: eq `1a`, lt `3a`, gt `5a`, min (ltn) `7a`, ge
  `ba`, le `da`, max (gtn) `fa`; "not equal" etc. swap X and Y.
- **Integer compare-select:** condition in bits 37:35, the M1's numbering
  (ult 1, ugt 2, seq 4, slt 5, sgt 6).
- **Integer sizes** (iadd/isub, byte 4): D bits 1:0, A bits 3:2, B bits
  5:4, each 0/1/2 = 16/32/64 bits (immediates 0): `15` = 32-bit, `00` =
  16-bit on halves (`0e 02 c1 c0 00 00` = r0l <- r0h + r0l), `2a` = **a
  native 64-bit add** (the A12's compiler needs four instructions), `1a` =
  64-bit D and A with a 32-bit B (address arithmetic with a shift).
  imadd's byte 4 differs (`0d` 32-bit, `0e` 64-bit product: `umulhi` writes
  r0_r1 and keeps r1).
- **fp modifiers** (byte 4): A abs 32, A neg 33, A 32-bit 34, B abs 35, B
  neg 36, B 32-bit 37, saturate 38 (fadd32 of two halves: 34 and 37
  clear). fma's C modifiers in byte 6: abs 48, neg 49, 32-bit 50.
- **fp16:** fma16 and the fp16 compare-selects are 8 bytes; rcp/floor on
  halves are the fp32 single-operand forms with bit 26 (16-bit source) clear
  and a 16-bit destination. The 16-bit compare-selects take fp
  comparisons only; x-droid's compiler widens a 16-bit select on any other
  condition to 32 bits and narrows the result (2026-11-24, Mesa `0045`).
- **bfi/bfeil:** A (byte 2), B (byte 3), sizes (byte 4), field width in
  bits 44:40, long flag 47, the shift (C) in byte 6. **asr:** A, B, sizes.
  **pop_exec:** count in bits 39:38. **while_icmp:** A, B, condition 37:35,
  count 39:38.
- **convert modes** (byte 2): f->u32 8, f->s32 9, u32->f a, s32->f b
  (16-bit destination for ->half).

**Coverage** (`tools/re/g10spec.py`, all 162 785 instructions of the corpus
and Apple's kernels): 65 % are in classes with an A11 field map, 24 % in
classes that are byte-identical to the A12 or are memory instructions
(applegpu's fields), 11 % left: push_exec (`26`), `71` (Apple's kernels
only: a destination and two typed operands, before push_exec), `ae`. Within
the mapped classes the undecoded bits are mostly byte 7 of the 8-byte forms
(bits 56-62: X/Y sizes and modifiers) and the `x2` class's bit 14 (a
seventh destination bit: more than 32 registers are addressable there).

Note (2026-12-07): these numbers are the count of 2026-11-23. Since then
push_exec (`26`) is decoded ("Control flow"), `71` is the end-of-tile
store (the notes at the lengths table), and byte 7 of the 8-byte forms
holds the register extension bits ("Registers above r31"). The `x2`
class's seventh destination bit is in use: a move from a uniform writes
registers up to r63 (Mesa `0093`, on the phone 2026-11-28). `ae` is still
not decoded: the emulator stops at it in Apple's end-of-tile shader
(`docs/G10-CAPTURES-SET4.md` section 2).

The count of 2026-12-07 (158 263 instructions; the tool's field table is
unchanged, only its class lists were corrected): 67 % in classes with an
A11 field map, 16 % in classes that are byte-identical to the A12 or are
memory instructions, 16 % in classes whose fields are in this document and
`docs/G10-TILE-STORES.md` but not in the tool's table (push_exec `26`, the
end-of-tile store `71`, the texture instructions `21`/`61`/`a1`, st_tile
`89`; the last two were counted as the A12's before), 0.3 % left (`08`,
`41`, `ae`).

## Reference encoder (`tools/re/g10enc.py`)

Instructions as semantic records (operation, destination, sources with
value/hint/size/abs/neg, saturate, selector, shift, width, ...), an
`encode()` and a `parse()`. The round trip parses every instruction of the
encodable classes (fp32/fp16 ALU, integer ALU, compare-selects) in the
corpus and Apple's kernels, encodes it again and compares the bytes:
**40 454 of 41 354 (97.8 %) come back byte-exact**; iadd, isub, bfi, bfeil
and all fp16 add/multiply/compare-select instructions completely, icmpsel
9282 of 9285, bitop 3273 of 3289. This is the template for the G10 packer
in Mesa (`docs/MESA-G10.md`).

Note (2026-12-07): the packer is `src/xdroid/compiler/xd_pack.c` in the
Mesa tree (`mesa/patches/0001` onwards). It also packs what this encoder
does not cover: moves, memory, control flow, varyings, textures, tile
stores and reads. The round-trip figures above are those of 2026-11-23.
Until 2026-12-07 `g10enc.py` had the first assignment for compare-select
immediates (B in 39:38, X in 57:56, Y in 61:60), put a 6-byte iadd's
immediate bits 7:6 in 45:44, and carried the register extension bits only
as raw fields. It now has the corrected fields below for the
compare-selects (each operand's two extra bits, an immediate's bits 7:6 or
a register's index bits 7:6: D 57:56, A 59:58, B 61:60, X 63:62, Y 39:38)
and for iadd/isub (no immediate bits in 45:44; the long form's byte 7 as
D 57:56, A 59:58, B 61:60), as the emulator and the Mesa packer have
(Mesa `0004`, `0007`, `0015`). The other long forms still carry byte 7 as
a raw field. The round trip of 2026-12-07: **40 673 of 41 354 (98.4 %)
byte-exact**; icmpsel 9285 of 9285, every fcmpsel class and iadd (8526)
completely. Not exact: fop `0a` (212 of 572), ffma `c6` (1 of 181) and
`ca` (54 of 60), imadd `8e` (548 of 658), bitop (3273 of 3289), fmul `4a`
(438 of 444), fadd `8a` (1274 of 1277).

Fields the round trip established (beyond those above):

- **8-bit immediates keep bits 7:6 apart from their operand byte:** B's in
  bits 45:44 (6-byte forms: fp, bitop; **not iadd/isub**, see below), and
  in compare-selects **B's in 61:60, X's in 63:62, Y's in 39:38**
  (corrected 2026-11-23: the clamps first read here, `1e .. .. 3f cb ..
  3f 30` = "x < 255 ? x : 255", have B = Y and cannot tell them apart;
  `1e 11 c4 24 4b 08 0d d0` = r2 < 100 ? 200 : 77 can).
- **iadd/isub bit 44** with a register B: B sign-extended (64-bit address
  arithmetic with a signed index).
- **icmpsel:** header bit 8 = 32-bit result, byte 4 bit 0 = the selected
  values X/Y are 32-bit (bits 1, 2: A, B 32-bit).
- **Long integer forms** (bit 47) without a third source carry byte 7 bits
  61:56 in three 2-bit groups: the register extension bits, D 57:56, A
  59:58, B 61:60 (see "Registers above r31").
- Carried as raw fields (their per-bit meaning not decoded): byte 4 of
  bfi/bfeil/asr/imadd (sizes), header bit 8 of the integer classes other
  than iadd/isub.

Still missing in the round trip: bit 25 of the fp single-operand form
(360 instructions), bit 60 of fp16 compare-selects (190), bits 43 and 62
of imadd (110), byte 7 of a few fp32 compare-selects (26).

## From comparing our compiler with Apple's (2026-11-23)

- **fma takes an 8-bit float immediate as B**, its bits 7:6 in bits 61:60
  (`ca 11 c4 0c 04 c6 04 10` = `fmadd32 r2, r2, 3.5, r3`).
- **Long-form iadd:** byte 7 bits 59:58 are A's immediate bits 7:6
  (`0e 22 00 84 11 80 00 04` = r4 <- #64 + r2), so at least part of byte 7
  in long integer forms is immediate extension, not register extension.
- **The 6-byte iadd/isub has no immediate bits 7:6** (on the phone,
  2026-11-23): `0e 08 40 00 05 10`, meant as r1 <- r0 + 64 with the 1 in
  bit 44, adds 0 on the GPU; bit 44 only sign-extends a register B. An
  immediate above 63 takes the long form, its bits 7:6 in 61:60 (`0e 10 c4
  3a 05 82 00 30` = + 250 << 2). Apple's code never has a short iadd with
  bits 45:44 set and an immediate B; the bitop does keep them there (`7e 02
  c0 3f 80 30` = and 0xff).

## Disassembler

`tools/re/g10dis.py FILE [OFFSET]` / `--hex "..."` disassembles A11 code
with the lengths and fields above. Instructions that are byte-identical to
the A12's (varyings, textures, tile stores, pixel ordering, jumps) and the
memory instructions (with bit 44 set) are decoded by applegpu.
`--check` compares the decoded destination and register sources with
applegpu's decoding of the A12 twin for every unambiguous corpus pair:
**104 of 105 agree** (the exception: one get_sr where the two compilers
allocate different registers). Apple's driver kernels decode cleanly, e.g.
the progress marker (`ds.g10p` record 0): `mov_imm r0l, 0x1;
device_store ...; stop`.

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

## Control flow (2026-11-23)

The A11 has the M1's execution-mask stack (applegpu's documentation): each
thread has a counter in **r0** (all 32 bits, see below), a thread is
active while it is 0; mask
instructions update the counters of all threads of the SIMD group and the
active mask with them, everything else runs on the active threads only.
Programs start with all threads active; before the first mask instruction
Apple's code sets `r0 = 0` as 32 bits (`d2 00 00 00 00 00`). That matters
(on the phone, 2026-11-23): with only r0l zeroed (`12 00 00 00`) and
leftover bits in r0h, every thread stays off after the first mask
instruction, never reaches `stop`, and the job never completes; zeroing r0
as 32 bits, with or without opcode bit 7 (`52`/`d2`), fixes it. Semantics
per thread (v = r0, n = the push
count): if: v != 0 -> v + n, else v = cond ? 0 : 1; else: v == 0 -> n,
v == 1 -> cond ? 0 : 1; while: v < n -> cond ? 0 : n; pop: max(0, v - n).
`jmp_exec_any` / `jmp_exec_none` (bytes identical to the A12's: `00 c0` /
`20 c0`, a signed 32-bit offset from the instruction) jump if any / no
thread is active.

Encodings (6 bytes), fields from pairs with the A12's compilation of the
same kernels (applegpu decodes the A12 side), and the condition codes from
kernels with each comparison:

| Instruction | Bytes | Fields |
|---|---|---|
| if_icmp | `1e` (header bit 8 clear; set = icmpsel) | A byte 2, B byte 3, byte 4: A 32-bit 1, B 32-bit 2, condition 5:3 (icmpsel's numbering: ueq 0, ult 1, ugt 2, seq 4, slt 5, sgt 6), n 7:6 |
| while_icmp | `9e` | as if_icmp |
| pop_exec | `de` | n in byte 4 bits 7:6 |
| if/else/while_fcmp | `xa` (fp32), `x6` (fp16), selector `(cc << 2) \| 2`: eq `2a`, lt `6a`, gt `aa` | A byte 2, B byte 3 (8-bit float immediates, bits 7:6 in byte 5 bits 5:4), byte 4: the A/B modifiers (as fadd) and the operation in 7:6 (if 0, else 1, while 2, the M1's numbering), byte 5: n in 7:6 |

Header bit 10 inverts the condition (`if_icmp r0l, nseq, ...` = `1e 04`);
fp masks also invert with bit 8 (`<=` compiles to `aa 01` = !(gt), `>=` to
`6a 01`), the two compose (Apple's `break` on `v <= 50` is `aa 07`). Bit 9
is a cache hint (applegpu shows `pop_exec r0l.cache` where the A11 has
`de 02`). The unconditional forms are fp16 compares of two zero immediates:
`push_exec r0l, 2` = `26 00 00 00 00 80` (if eq 0.0, 0.0), `else_exec
r0l, 1` = `26 00 00 00 40 40`, Apple's else for both fp and integer ifs.

Apple's patterns: `if (c) { A } else { B }` = if (n 1), A, else_exec 1, B,
pop 1, with `jmp_exec_none` over a part no thread runs. A loop = `push_exec
2`, body, `while (stay) 2`, `jmp_exec_any` back, `pop_exec 2`, guarded by
an `if ... 1` / `pop 1` when the first iteration is conditional. A `break`
at the loop's top level is a `while` (the condition to stay, n 2). The fp
mask form is 6 bytes long. Before this was decoded it read as an 8-byte
compare-select; the corpus and Apple's driver kernels only contain the
`26` forms.

x-droid's compiler (`docs/MESA-G10.md`) uses the same instructions. For a
`break` or `continue` nested in ifs it writes r0l directly on the active
threads (the number of ifs to its loop + 2 for break, + 1 for continue)
and recomputes the mask with `pop_exec 0`. ALU writes to r0l do not change
the mask by themselves.

## Registers above r31 (2026-11-23)

An operand byte reaches 64 halves (r0-r31). The A11 has up to 128
registers (the launch word's 16 chunks of 16 halves), and an operand's
half index bits 7:6 sit **where an 8-bit immediate keeps its bits 7:6**,
2 bits per operand:

| Form | D | A | B | C |
|---|---|---|---|---|
| fp ALU, 6 bytes (fadd, fmul) | 41:40 | 43:42 | 45:44 | |
| fmadd, 8 bytes | 57:56 | 59:58 | 61:60 | 63:62 |
| bitop, 6 bytes | 41:40 | 43:42 | 45:44 | |
| iadd/isub long form (bit 47) | 57:56 | 59:58 | 61:60 | |
| compare-selects (fp and integer, 8 bytes) | 57:56 | 59:58 | 61:60 | X 63:62, Y 39:38 |
| imad, bfi, bfeil (8 bytes) | 57:56 | 59:58 | 61:60 | 63:62 |
| convert (6 bytes) | 41:40 | | source 45:44 | |
| x2 class (mov, get_sr, uniform store) | | | source 27:26 (byte 3 bits 3:2) | |
| device load/store | data register 41:40, base 8 bits (19:16, 39:36) | | | |

From kernels with twelve live float4/uint4 values, where Apple's compiler
goes up to r49 (`g10test.py` regs48, iregs48, inputs exact in any order of
evaluation): `8a 2b ca 4c 24 15` = fadd32 r37, r37, r38; `0e 22 a4 b6 15
80 00 01` = iadd r36, r18, r27; `7e a0 fe c8 67 11` = xor r52, r31, r36.
Decoded that way, the emulator reproduces the host C results exactly. The
6-byte iadd has no such bits (its byte 5 holds the shift and the sign
extension); Apple uses the long form for operands above r31, and the
8-byte multiply-add with C = #0 for a multiply. The compare-select and
imad/bitfield positions come from searching every assignment of the
2-bit fields to operands against the C results of register-heavy kernels
(`g10test.py` sel40, isel40, mad40, bf40, cvt40): the compare-selects
have exactly one, the others the one above among few, consistent with
fmadd and the long iadd. Not yet seen above r31: masks, asr, the 6-byte
imul.

Notes (2026-12-07):

- **Confirmed on the phone, 2026-11-23:** the register-heavy kernels
  (regs48, sel40, mad40 and the others) match on the GPU with these bits
  (Mesa `0007` and `0015`; `docs/MESA-G10.md`, "Result on the phone").
- **More forms with extension bits, found later:** the vertex output
  (register bits 7:6 in byte 3) and the varying read's long form (byte 7),
  both under "Graphics I/O" (Mesa `0080`); the texture sample's long form,
  whose byte 9 bit 0 is the destination's bit 6, so a result reaches r63
  (Apple's fragment program with 12 textures samples into r44; Mesa `0093`,
  on the phone 2026-11-28); the `x2` class's 7-bit destination (a move
  from a uniform up to r63, Mesa `0093`).
- **What x-droid's compiler allows above r31** (`xd_ra.c`): fadd, fmul,
  fma, bit operations, both compare-selects, bfi, bfeil, convert, multiply
  and multiply-add, register copies, loads and stores, vertex outputs and
  varying reads. Every other form keeps its operands in r0-r31, among
  them an iadd with a sign-extended B, the single-operand fp operations,
  the mask instructions, asr, a sample's coordinates, and tile stores and
  reads. For those nothing above r31 has been seen or tried.

## Spills: thread-private scratch memory (2026-11-23)

With more values live than 128 registers hold (`g10test.py` spill160: 160
live 32-bit values), Apple's code spills with ordinary loads and stores
that have **bit 28** set and base 0: the address is the thread's own
scratch memory plus the offset. A 32-bit register goes out as two 16-bit
elements (format i16, mask xy): `c5 60 00 11 00 c0 30 00` stores r12 at
slot 0, `c5 68 20 11 ...` r13 at slot 2 (offsets in 16-bit units); the
loads are `85 ..` with the same fields, and unlike other loads without
bit 26. The emulator, given per-thread scratch, reproduces the kernel's
C results. The driver has to give the pipeline that scratch memory (not
yet found on the driver side).

Note (2026-12-07): still open, and so never run on the phone. x-droid's
compiler emits these accesses (Mesa `0016`) and reports the scratch size
per thread, but neither compute nor render jobs set scratch memory up, and
the driver refuses a program that spills. In practice nothing spills:
spill160 itself no longer does since Mesa `0017`, and Skia's and dEQP's
shaders do not since Mesa `0060`, `0063` and `0093`. iOS's side is
`AGXSpillBufferManager` (`docs/MESA-G10.md`, "Not covered yet").

## Graphics I/O, first look (2026-11-23)

From the corpus's render pipelines (`tools/re/g10-corpus/render.metal`,
`g10isa.py fs_X.vs fs_X.fs`). applegpu does not decode the A12's forms of
the varying instructions either, so these fields come from varying the
kernels:

- **Vertex inputs:** vertex_id arrives in **r5** and instance_id in **r6**
  (plus the base instance from u4: `c2 08 08 00`, `iadd r4, r4, r6`), no
  instruction reads them; buffer 0's address is u0_u1. `vid + 3` is `0e 22
  03 8a 11 00` (iadd r4, #3, r5).
  Confirmed on the phone: r5 since the first renders (2026-11-23, Mesa
  `0021`); r6 on 2026-11-28, when instanced draws went into the draw
  command (Mesa `0115`: the hardware's instance index starts at 0 for
  every draw, the shader adds the draw's first instance). An iOS capture
  shows the same add of the base instance from u2
  (`docs/G10-CAPTURES-SET4.md` section 8).
- **Vertex outputs:** `01 RR SS 80` (4 bytes) per 32-bit component: the
  register in byte 1 (header layout: bits 15:10, bit 8 = 32-bit), the
  output slot in byte 2 as `0x40 | n` (position in slots 0-3, then the
  varyings in declaration order), bit 7 of byte 0 on the last output
  (`81 09 45 80`). Half varyings go out as 32-bit components.
- **Varyings in the fragment program:** `51 DD SS FF` (4 bytes; 8 bytes
  with byte 3 bit 7, which Apple uses on the first one: `51 02 01 80 00
  00 10 00`). Byte 1: the destination (`02` = r0 as 32-bit components,
  `00` = r0l as halves), byte 2: the slot in bits 5:0 and the component
  count in bits 7:6 (0 = 4, 1 = 1, 2 = 2: fs_col `01`, fs_discard's uv.x
  `41`, fs_uv `81`). The slots are the vertex outputs' in declaration
  order, 3 lower: fragment slot k = vertex slot k + 3, so slot 0 is the
  position's w and the first varying starts at 1. One read can span
  varyings: fs_mul (uv 1-2, col 3-6) reads slots 1-4 (uv.xy, col.xy) with
  `51 02 01 80`, multiplies, then col.zw with `51 12 85 00`. Checked with
  the emulator on Apple's fragment programs (`tools/re/g10gfx.py`).
- **More than 64 slots, registers above r31** (2026-11-27, Apple's
  compiler on pipelines with 6 to 20 vec4 varyings,
  `scripts/host/g10-compile.py`): the vertex output's byte 3 holds the
  register's bits 7:6 (bits 24-25) and the slot's bit 6 (bit 26): the
  position from r80 is `01 81 40 82`, slot 64 `01 81 40 84`. The varying
  read's long form does the same in byte 7 (destination bits 7:6 in bits
  56-57, slot bit 6 in bit 58): r72 from slot 1 is `51 42 01 80 00 00 10
  02`, r38 from slot 65 `51 62 01 80 00 00 00 04`; Apple takes the long
  form for these even without flags. Slots go up to 127 (Metal's 124
  fragment input components on the A11, plus w and z).
  Confirmed on the phone 2026-11-27, Mesa `0080`: 16 vec4 varyings, and 15
  with a flat vec4 read from slots 62-65, render identical to the
  reference.
- **`08 00` between the vertex outputs:** past 32 output slots Apple's
  programs store the outputs in slot order with `08 00` before the first
  store to slot 32 and before the first to slot 64 (6 and 7 vec4: none;
  8 to 12: one; 20: two); only the final store has bit 7. Ours do the same
  (`ST_VAR_FENCE`). What `08 00` does on the GPU is not known; `08 01` is
  the stop.
  It is needed (on the phone, 2026-11-27, Mesa `0080`): before the
  compiler emitted it, vertex shaders with more than 32 output slots went
  wrong. Apple's fragment programs also have it after a depth output when
  an attachment from 3 up is stored (`docs/G10-TILE-STORES.md`, "Ours").
  What it does is still open.
- **Depth output** (2026-11-27, Apple's compiler on fragment functions
  with `[[depth(any)]]`/`[[depth(greater)]]`: the same code): `41 fe RR
  23`, the 32-bit float's register as a header's destination (`20` = r4,
  `10` = r2, so r0-r31), all samples (`fe`), between `48 01 00 00` and
  `58 01 00 00` where a discard alone has its `c1 fe RR 23`: after wait
  `00c2` (and the tile read and blend, then wait `04` before the store),
  after control flow. A depth-only function (no colour) ends with the
  `41` and the stop (no `58 01`, no store). With a discard as well, the
  discard comes early as `c1 20 02 20` (the flag register `20` = r4l,
  non-zero drops the pixel) right after wait `00c2` or the tile read, and
  the `41` at the end; ours keeps its `c1 fe RR 23` (the keep flag) in
  that early place. Apple does not clamp the depth in the shader.
  Confirmed on the phone 2026-11-28 (Mesa `0081`, and `0084` for the
  draw's state: pass type 2 with the depth-feedback test bit, as iOS sets
  it): dEQP's shaders.fragdepth 18 of 18. The register is not limited to
  r0-r31: with 8 attachments Apple's compiler put the depth in r32, `41 fe
  00 27` (`docs/G10-TILE-STORES.md` section 1), byte 3 `27` where the
  lower registers have `23`. That is one case; our compiler keeps the
  depth in r0-r31.
- **Derivatives** (2026-11-28, Apple's compiler on dfdx/dfdy/fwidth):
  single-operand fp ops of the `0a` class, `0a DD AA 24` dfdx and `0a DD
  AA 34` dfdy (fop 4 and 6 in bits 7:3 of byte 3, with sin_pt_1 `54` and
  sin_pt_2 `74`; 6 bytes with `80 00` on a last use), 16-bit with the size
  bits clear (`0a 00 c0 a0 80 00`); fwidth is fabs(dfdx) + fabs(dfdy)
  (`8a 01 c6 c0 2d 00`). A program with derivatives reads its first varying
  without the long form's `10`, as sampling programs do (the quad's helper
  invocations must keep running).
  Confirmed on the phone 2026-11-28 (Mesa `0085`). One more rule from the
  phone (Mesa `0097`): a program with derivatives must not set the "kill
  helpers" bit on its last texture sample either, or a derivative of the
  sampled value is wrong along primitive edges.
- **Constant buffers:** a small Metal `constant T &x [[buffer(1)]]` (a
  float4x4) is not read from memory: Apple's vertex program expects its
  contents preloaded in uniforms from half 8 (`mov r8, u4`, ...), i.e. the
  driver pushes it with the uniform DMA. GLSL's push constants after a
  64-bit address (`{ Vec4s p; mat4 m; }`) land in the same place.
- **The fragment slot layout is per pipeline** (more pipelines,
  `tools/re/g10gfx.py`): slot 0 is w when there are perspective varyings
  (flat or noperspective ones alone: none), then z when the program reads
  the position's z, then the varyings in declaration order. fs_mul: w 0, uv 1-2, col 3-6; a colour pipeline that reads z: w
  0, z 1, col 2-5; fs_fragcoord (no varyings): z 0. The driver programs
  the same layout.
- **Three varying reads, one format:** `51` perspective, `11` without
  perspective (noperspective, and z: `11 12 40 00` = r2 <- slot 0), `91`
  flat (one component per read in Apple's code). **A flat read writes
  three 32-bit registers from its destination, the value in the third**
  (`91 1a 41 00`: r3, r4 zeroed, the value in r5; corrected on the GPU
  2026-11-23: read into ascending registers, every component but the last
  came out 0). Apple reads a flat vector's components into descending
  registers (x into r5, ..., w into r2), so each read's zeros land on
  registers still to be written.
- **The long form** (byte 3 bit 7, 4 more bytes `00 00 FF 00`): FF = `10`
  on the first read of a pipeline that has varyings (any kind; a pipeline
  without varyings reads z in 4 bytes), `02` centroid, `01` per-sample
  position; they combine (`12` = first + centroid).
  Centroid reads run on the phone since Mesa `0079` (2026-11-27), at one
  sample per pixel, where the centroid is the pixel's centre. What the
  two flags do under multisampling has not been looked at on its own.
- **`10` ends the helper invocations** (measured on the GPU, 2026-11-25):
  Apple sets it only in programs without texture samples. Its cube and 2D
  sampling programs read their first varying in the short form (`51 03
  c1 00`, iOS capture `cube-*`). With `10`, helper invocations still
  receive that read's value but not the arithmetic after it: a sample
  coordinate computed from a varying was garbage in them, and the
  derivatives across 2x2 quads on triangle edges selected levels up to 6
  for 1. Coordinates read straight from a varying were unaffected.
- **16-bit varyings** travel as 32-bit floats: the vertex program rounds
  to fp16 and widens, the fragment program reads them into halves (size
  bit clear: `51 10 83 80` ...). Integer varyings are flat 32-bit.
  A 32-bit varying used only as fp16 (`half4(in.col)`) is read the same
  way. **The interpolator's fp16 rounding is not a convert's** (GPU,
  2026-11-23): reading 32 bits and converting with `fadd r0l, r9, -0`
  gave one unit more in 13 of 124 pixels of a colour triangle after the
  render target's unorm8 conversion; the half read matches Apple's
  output exactly.
- **Fragment position:** x and y as integers from sr80/sr81 (`get_sr`,
  then u2f and + 0.5), z as above. front_facing is sr62 (`a2 08 3e 00`):
  1 for a back-facing triangle, 0 otherwise (Apple's `ff ? u[0] : u[1]`
  loads `u[sr62]`; on the GPU, 2026-11-24, it is 0 for the triangles
  PPP_CTRL's cull mode 1 keeps).
- **Output:** `wait_pix` (`48 00 c2 00`, `48 0c 00 00`) and the tile store
  `09 RR 00 00 00 00 f2 ff`, byte-identical to the A12's (applegpu:
  st_tile): the colour's first register in the header's destination
  field (`09 02` = r0, `09 12` = r2), byte 6 bit 1 = 32-bit components
  (fs_half: `f0 ff` from r0l-r1h).
  Since 2026-11-28 `docs/G10-TILE-STORES.md` has the whole instruction:
  the `2` in byte 1 is not part of the register but two bits of a 4-bit
  format (4 = unorm8), byte 2 holds the attachment's byte offset in the
  tile pixel, byte 6 bits 4-7 the component mask and byte 7 the sample
  mask. The compiler packs all of it since Mesa `0088`; on the phone with
  Mesa `0092` and kernel patch 0057 (2026-11-28).
- **discard:** a keep flag (16 bits), then `48 00 c2 00`, `48 01 00 00`,
  `c1 fe RR 23` (RR: the flag's register as a header's destination, `10`
  = r2l), `58 01 00 00`, the rest of the program, `48 0c 00 00` and the
  tile store. **The flag is the pixel's sample mask** (measured on the GPU
  2026-11-24): bit 0 keeps the one sample, 0 discards. Apple's compare-
  select immediate `01` read as an fp16 small float (0.015625, `0x2400`)
  has bit 0 clear and discarded every pixel; 1 or `0xffff` work. The
  discard takes effect only in a punch-through draw (ISPA pass type 2);
  opaque (0) and fast punch-through (4) ignore it. With a tile read
  ([[color(0)]]) Apple orders: wait `00c2`, wait `08`, the read, wait
  `01`, `c1 fe RR 23`, `58 01`, the rest, wait `04`, the store.
- **sin:** Apple's sin() is x · 1/τ (an fma adding 0.25 for cos),
  floor and subtract (fract), times 4, then `0a .. .. 54` (sin_pt_1) and
  `0a .. .. 74` (sin_pt_2) and a multiply of the two, as on the M1.
- **mulhi:** `imadd` with a 64-bit product (byte 4 `0e`) of two 32-bit
  registers, the high register kept; byte 5 `00` unsigned, `18` signed
  (Apple's `mulhi(uint, uint)` / `mulhi(int, int)`).

## Textures (2026-11-23)

From Metal variants compiled by Apple (`.cache/g10test/tex`), checked with
the emulator's texture model (`tools/re/g10emu.py`: each result a value
derived from every field the instruction passes) on Apple's programs and
on ours (`tools/re/g10gfx.py`, 11 texture pipelines):

`21 DD TS CC MM LL` [`RR 80 00 KK`], 6 bytes, 10 with byte 5 bit 7:

| Field | Bits | Values |
|---|---|---|
| operation | byte 0 | `21` sample, `61` read (integer coordinates; the M1's `31`/`71` differ in the same bit 6); bit 7 for 3D and arrays (`a1 02` 3D, `a1 01` 2D array) |
| destination | byte 1 bits 7:2 | half index; the components in the mask come back **packed** (mask `0c` writes z, w to the first two registers) |
| dimension | byte 1 bits 1:0 | 1D 0, 2D 1, 3D 2, cube 3 |
| texture, sampler | byte 2 | texture in 3:0, sampler in 7:4 (`12` = texture 2, sampler 1) |
| coordinates | byte 3 bits 5:1 | 32-bit register (`0b` = r5), consecutive components |
| 32-bit result | byte 3 bit 0 | clear: fp16 results in halves (texture2d<half>) |
| last use | byte 3 bit 6 | set when the coordinates are not read again |
| mask | byte 4 bits 3:0 | components returned |
| gather | byte 4 bit 6, component in 5:4 | `4f`, `5f` (y), `7f` (w); 4 results |
| LOD mode | byte 5 bits 2:0 | the M1's: 0 implicit, 2 level from a 16-bit **uniform** (byte 6 its half; Apple's "level 0" and reads point at a uniform the driver keeps 0), 4 gradients, 5 bias, 6 level, in a 16-bit register (fp16, integer for reads) |
| kill helpers | byte 5 bit 3 | on the program's last texture instruction (the M1's "kill") |
| long form | byte 5 bit 7 (bit 6 always set) | byte 6 = the LOD register or uniform (half index; gradients there), `80`, byte 8 = the extra operand (half index \| 1; with compare and offset: the reference, then the offset), byte 9 = kind: offset `40`, compare `80`, plus the LOD operand: fp16 register or gradients `10`, integer `30`, none `20`, none with compare `0` (`c0` compare + offset, `90` compare + level, `50` offset + gradients) |

- **Offsets** are packed 4-bit signed values, x in 3:0, y in 7:4, z in
  11:8, in a 16-bit register (`mov_imm r2l, 0xe1` = (1, -2); (-8, 7) =
  `0x78`; 3D (1, -1, 2) = `0x2f1`).
- **Compare** (depth textures): the reference is a 32-bit register (the
  extra operand), one result (mask `01`); gather_compare uses the gather
  bits with it.
- **Gradients:** dPdx and dPdy interleaved, (dx.x, dy.x, dx.y, dy.y) and for
  3D and cube (dx.z, dy.z) after them: Apple shuffles `gradient2d(col.xy,
  col.zw)` into that order.
- **Arrays:** the layer as a 16-bit integer right after the 32-bit
  coordinates, converted with convert mode 4 (float -> 16-bit unsigned,
  Apple's only use of that mode); Apple clamps the layer of reads to the
  array size it reads from a uniform.
- **Sizes and levels** use no texture instruction: Apple's driver puts
  them in uniforms (`get_width()`: u0; at a level, the preamble computes
  max(1, w >> level)).

Apple numbers the textures and samplers a pipeline uses from 0, so the
index fields only show with several textures. Apple uses the long form
for 2D textures, explicit LODs and extra operands and the short one for
3D, cube and arrays; some 2D samples with computed coordinates take the
short form too (`cm_a`-`cm_c` against `m_auto`, with the same structure):
which one Apple picks there is not understood, both carry the same
fields. Usually the long form follows coordinates read straight from a
varying and the short one coordinates computed by fp arithmetic, but
`m_auto` and `m_half` break that. The long form's fixed byte 7 (`80`)
sets bit 63, which on the M1 is the texture instruction's "slot to pass to
wait": possibly the forms differ in which wait slot reports the result.
Only the phone can tell; x-droid's compiler uses the long form, Apple's
usual choice, with the wait it emits anyway. The texture results arrive asynchronously (`wait`), as loads.

Notes (2026-12-07), from the driver on the phone:

- **Both forms work with the same wait.** The compiler takes the long
  form for 2D textures, explicit LODs and extra operands, and the short
  one for 3D, cube and arrays, as Apple does. 2D and cube sampling run on
  the phone since 2026-11-23 (Mesa `0023`, `0037`), 3D and arrays since
  2026-11-27 (Mesa `0077`); dEQP-GLES3's texture group passes 6481 of 6481
  (Mesa `0108`). Why Apple takes the short form for some 2D samples is
  still not understood.
- **Results up to r63:** in the long form byte 9 bit 0 is the
  destination's bit 6 (Apple's fragment program with 12 textures; Mesa
  `0093`). The coordinates stay in r0-r31.
- **Offsets** are -8..7, as the 4-bit fields say (Mesa `0098`).
- **Cube gradients are not settled.** With the gradients in the order
  above, the hardware ignored the x gradients of dEQP's textureGrad cases
  on the +Z face. The driver now computes the level from the gradients in
  the shader and samples cube maps with an explicit level (Mesa `0107`).
  2D, 2D-array and 3D gradients pass as described.
- **Kill helpers:** a vertex program's sample does not set the bit
  (Apple's has none, Mesa `0090`), and a fragment program with derivatives
  does not either (Mesa `0097`).
- **Vertex programs:** iOS's own vertex sample uses LOD mode 2 with a
  uniform the driver keeps 0 (`docs/G10-CAPTURES-SET4.md` section 7); ours
  passes the level in a register. Vertex textures run on the phone since
  Mesa `0093`.
- **Sizes and levels:** our driver fills a block of 16 bytes per texture
  the shader asks about (Mesa `0011`, `0087`).

## Next

1. The remaining fields: the `x2` class's other members, the A11-only
   instructions of the driver kernels (`41`, `71`, `11`, `c1`), the long
   forms' register extension bits (more than 32 registers).
2. Graphics: vertex and fragment programs (varyings, tile stores, the
   preamble) for the driver's render path.

Both points are the plan of 2026-11-23 and are done, except `41 01 00 80`
in Apple's driver shaders: the sections above have the `x2` class, `41`
as the depth output, `71`, `11`, `c1` and the extension bits, and the
driver's render path runs on the phone (`docs/MESA-G10.md`).

**Open on 2026-12-07:**

- Scratch memory for spills: the driver's side is not found ("Spills").
- What `08 00` does between vertex outputs and after a depth output.
- `41 01 00 80` before the stop of Apple's driver shaders, the `ae`
  instruction of Apple's end-of-tile shader, and the undecoded bits listed
  under "Coverage" and "Reference encoder".
- Which texture form Apple picks for 2D samples, and why the hardware's
  cube gradients failed dEQP's cases ("Textures").
- Operands above r31 for the mask instructions, asr, the 6-byte imul, and
  tile stores and reads.
- `tools/re/g10fields.py` and the field table in `g10spec.py` have not
  followed the findings after 2026-11-23, and `g10dis.py` prints the
  texture instructions, tile stores and reads and the end-of-tile store
  with raw operand bytes; `g10enc.py` does not yet re-encode every fop,
  ffma and imadd ("Reference encoder"). The emulator, the length function
  and the Mesa packer have the fields.
