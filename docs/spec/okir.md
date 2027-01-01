# okir

The form of a program between what okbc reads it from and what it writes it as. It is internal: nothing outside okbc
reads it, and it changes without notice. It is stated here because every back end is held to it.

## What it is made of

| | |
|---|---|
| module | functions, imports, data, signatures of calls through an address, the addresses such a call may go to, the functions a runner calls by name |
| function | a name, the address it was read from, a signature, blocks; the first block's parameters are the function's |
| block | parameters, operations, one end |
| value | given once, by an operation or as a block's parameter; one type |
| type | `i32` `i64` `f32` `f64` `v128`; an address is an `i64` |

There are no flags. A register is a variable while a decoder writes it (`get`, `set`) and a value after; a write of 32
bits is an `i32`, widened where 64 are read. A comparison is made where its answer is used. What a task keeps besides
its memory is numbered words (`slot.get`, `slot.set`); word 0 is the thread's, and from word 15 on are the addresses of
what the thread has of each image's variables, 0 where that was not asked for yet.

A constant may be none (`extra` 1): what a register holds that nothing was written to. Any bits will do for it: a store
of it is left out, and an edge does not write it.

## Rules

1. Every operation is defined for every input. A division by 0 is 0, the smallest integer divided by −1 is itself, and
   a shift is by its amount modulo the width. A processor that does otherwise is said so by what decodes it, a target
   that does otherwise by what writes for it.
2. A value is given before it is used, on every way there.
3. An edge gives a block what it takes. All of an edge's arguments are read before a parameter is written. No edge
   leads to the first block.
4. An access past the memory ends the program and says at which instruction.
5. Every operation carries the address of the instruction it was read from.

`verify` checks 2 and 3, the types and the bounds of every index, and names every place that does not hold.

## Operations

| | |
|---|---|
| `const` | the bits given; of an `i32`, the lower half |
| `place` `i64 n` | *n* past where the image is placed: an address of an image that says where it lies only once it runs |
| `add` `sub` `mul` `div.s` `div.u` `and` `or` `xor` `shl` `shr.s` `shr.u` `rotr` | two integers of one type |
| `mul_high.s` `mul_high.u` | the upper half of the product |
| `clz` `ctz` `byte_swap` `bit_reverse` `popcount` | one integer; `clz` and `ctz` of 0 are the width |
| `extend.s` `extend.u` T `%v, n` | the lowest *n* bits, widened to T |
| `trunc` `i32 %v` | the lower half of an `i64` |
| `bits.s` `bits.u` T `%v, at, n` | *n* bits from bit *at*, widened |
| `insert` T `%v, %part, at, n` | `%v` with *n* bits from *at* taken from the lowest of `%part` |
| `eq` `ne` `lt.s` `lt.u` `le.s` `le.u` | 0 or 1 |
| `carry.add` `overflow.add` `overflow.sub` | whether the sum carries out, whether the signed result does not fit |
| `select` T `%c, %a, %b` | `%a` where `%c` is not 0 |
| `load` `load.s` T *n* `%a + k` | *n* bytes at `%a` + *k*, the lowest first, widened by zeros or by the sign |
| `store` T *n* `%a + k, %v` | the lowest *n* bytes of `%v` |
| `atomic.load` `atomic.store` | the same, at once for every task, in one order for all |
| `atomic.add` `atomic.and` `atomic.or` `atomic.xor` `atomic.swap` | at once; give what was there |
| `atomic.cas` T *n* `(%a, %expected, %new)` | stores `%new` where `%expected` was; gives what was there |
| `fence` | orders what comes before with what comes after |
| `memory.copy` `(%to, %from, %n)` | as if through a copy of its own |
| `memory.fill` `(%to, %byte, %n)` | |
| `get` `set` | a variable of the function; only between decoding and `values` |
| `slot.get` `slot.set` | a numbered word of the task |
| `call` `@f(…)` | a function or an import |
| `call.indirect` `s %a(…)` | the function at the address `%a`, of signature *s*; one that is not callable or does not fit ends the program |

Floating point is IEEE 754, rounded to nearest, ties to even.

| | |
|---|---|
| `f.add` `f.sub` `f.mul` `f.div` `f.min` `f.max` `f.neg` `f.abs` `f.sqrt` `f.ceil` `f.floor` `f.trunc` `f.nearest` | of a type, or in every lane of a vector |
| `f.fma` `%a, %b, %c` | `%a` × `%b` + `%c`, rounded once |
| `f.eq` `f.lt` `f.le` | 0 or 1; in lanes all ones or 0 |
| `convert.s` `convert.u` | an integer to the nearest float |
| `truncate.s` `truncate.u` | a float to an integer toward zero, held to what fits; of a NaN, 0 |
| `demote` `promote` | between `f64` and `f32`; of a vector, two doubles to the two lower singles (the upper 0), or the two lower singles to two doubles |
| `bitcast` | the same bits as another type of the same width |

Vectors are 16 bytes, read in lanes of 1, 2, 4 or 8 bytes.

| | |
|---|---|
| `vector` `splat` `lane` `lane.s` `replace` | a constant, one integer in every lane, one lane out, one lane replaced |
| `shuffle` `pick` | bytes of two vectors by constant names; bytes of one by the names another gives |
| `vector.and` `vector.or` `vector.xor` `vector.andnot` `vector.not` `bit_select` | on the bits |
| `lanes.add` `lanes.sub` `lanes.mul` `lanes.min.s` `lanes.min.u` `lanes.max.s` `lanes.max.u` `lanes.neg` `lanes.abs` `lanes.popcount` | lane by lane |
| `lanes.eq` `lanes.lt.s` `lanes.lt.u` `lanes.le.s` `lanes.le.u` | lane by lane; a lane of the answer is all ones or 0 |
| `lanes.shl` `lanes.shr.s` `lanes.shr.u` | every lane by an `i32`, modulo the lane's width |
| `lanes.add_sat.s` `lanes.add_sat.u` `lanes.sub_sat.s` `lanes.sub_sat.u` `lanes.avg.u` | held to the lane's range; the average rounded up |
| `lanes.q15` `lanes.dot` | the rounding upper product of 16-bit lanes; the two products of each pair added into lanes of 4 |
| `widen_low.s` `widen_low.u` `widen_high.s` `widen_high.u` | half of the lanes, each widened |
| `narrow` `narrow.s` `narrow.u` | the lanes of two vectors held to half the width |
| `aes.sub` `aes.unsub` | every byte through the S-box of AES, or back |
| `carryless` | two `i64` multiplied as polynomials over GF(2), 128 bits |
| `crc` `(%c, %v)` | the reflected CRC of `%c` by the polynomial given, over the lowest bytes of `%v` |
| `protect` `leave.to` `resumed` `caught` | see below |
| `hold` `held` `unwind` | see below |
| `hear` `(%sp)` | at the head of a loop: where the program is asked for something, the function is called whose address is at the address the instruction names, its stack ending at `%sp` ([module.md](module.md), M-29) |

A block ends with `jump`, `branch %c then, else`, `choose %n edge, …` (the last edge where *n* names none), `give`
or `trap`.

## Leaving and coming back

A function may list addresses it can be come back into (`resumes`). `protect (%sp)` says with which stack pointer the
activation was entered; `leave.to (%address, %sp, %x0, %x1)` ends activations up to the innermost one that resumes at
`%address` with a stack pointer above `%sp`, and begins that function again at its first block. `resumed` says at which
place, 0 on a first entry; `caught` gives `%x0` or `%x1`. The variables named in `kept` keep their values across.

A function may also list addresses behind its calls under which a program can begin a copy of itself (`entries`).
`unwind (%record)` ends every activation above the runner's call, and each function with `entries` writes a record below
the last one as it passes: what it last gave `hold` at each place of the record, the number the instruction names.
Made anew from a record, the function reads it with `held (%record)` and goes on behind the same call
([module.md](module.md), M-20). The places are x19 … x28, x29, sp, the lower halves of v8 … v15, which call the
activation was in, and what was kept at calls of `setjmp`.

## Text

```
func @half 0x500 (i32) -> (i32) {
b0(%0: i32):
    %1 = const i32 1
    %2 = shr.u i32 %0, %1                        ; 0x504
    give %2
}
```

What `print` writes, `parse` reads back to the same module. Tests are written in it.

## Running

`run` does what a module says, one operation after another, over an array of bytes. It is slow and it is the reference:
a back end is right where it gives what `run` gives. It does not make activations anew.
