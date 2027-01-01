# The module that is written

What a WebAssembly module written by okbc takes from who runs it, and gives. The runner is an implementation of
openkal in the module's host; it knows nothing of okbc but this.

## Memory

| | |
|---|---|
| M-1 | The module imports its memory, `okbc.memory`: wasm32, shared, with a maximum of 65536 pages. The runner makes a shared memory of at least ⌈`end` / 65536⌉ pages, with any maximum up to that. |
| M-2 | The image lies at `okbc.base`, an exported constant (`i32`), a multiple of 65536 and not 0, as a loader maps it: its ELF header and program headers are there where they lie in a loaded segment, as in every image `okld` writes, and with them the dynamic section and the notes; `e_phoff` there is the program headers' distance from `okbc.base`, wherever they lie in the file. The bytes of the instructions that were translated read as 0: nothing runs them there, and what lies among them that is not an instruction is kept. The first 65536 bytes hold nothing of the image: see [below](#the-first-65536-bytes). `okbc.base` is 65536 but for an image that holds at one address, whose own it is; what lies between is the runner's. |
| M-3 | `okbc.end`, an exported constant (`i32`), is the first address past the image and what the module keeps with it. What lies above is the runner's to give out (`kal_alloc`, `kal_region_*`, `kal_map_*`). |
| M-4 | Pointers in memory are 64 bits wide, their upper half 0. |

### The first 65536 bytes

Nothing of an image lies there, and a runner gives them to a program as zeros. Every module over the memory shares
these words:

| At | |
|---|---|
| 112 | a lock under which 16 bytes are changed as one, which WebAssembly has no operation for |
| 108 | counts the changes of code that the program writes (M-33) |
| 116 | not 0 while a handler runs at a turn of a loop (M-29) |
| 120 | the word that says that the program is asked for something (M-29) |
| 124 | the word that stops the program (M-21) |
| 32768 … 65535 | the numbers of the images that lie in each part of the memory (M-25) |

The bytes from 1024 to 32767 are the runner's own.

### What is written there

The module writes its data and its relocated pointers into memory as it is instantiated, once for each memory: a
second instance over the same memory is told by the global `okbc.started` (imported, `i32`; not 0: the memory is
already filled).

An instance can be used again once nothing runs in it: for a task over the same memory, or, where the memory was
cleared, for the program from its beginning. The runner calls `okbc.renew(first: i32)` before it enters it: the
instance is then as a new one, and where `first` is not 0 the module's data was written into the memory again. That
costs a fraction of a second instantiation, whose time grows with the number of functions.

The initialisers and finalisers of the image are not run by the module. The runner reads them from the dynamic section
at `okbc.base` (M-2) and enters each with `okbc.enter`: the initialisers before the entry, the finalisers after it, as
a loader does.

## What it asks for

| | |
|---|---|
| M-5 | Every name the image imports, of openkal (`kal_…`) and of the loader (`oki_…`) alike, is imported as a function `kal.<name>` of the type (`i64` × 8, `i64`) → `i64`. |
| M-6 | The first eight are the call's arguments in order, a pointer or a number in each; what the call does not have is not defined. The ninth is the stack pointer: a ninth argument and on lie there, eight bytes each. |
| M-7 | The result is the call's, widened by its sign where it is an `int`. A call that gives nothing gives anything. |
| M-8 | A runner that finds a pointer or a size whose upper half is not 0 refuses the call with `kal_err_invalid`. |

A runner may make a call wait: the functions are then `WebAssembly.Suspending`, and what enters the module is
`WebAssembly.promising`.

### Names imported weakly

The image takes the address of an import only through words of its memory that its relocations name (those of its
table of addresses and its data): the address of an import is a number below `okbc.base`, and a call to it through such
a number reaches the import. The custom section lists under `weak` each name imported weakly with those words. For a
weak name the runner does not have, it gives a function that is never called and writes 0 into each of the name's words
before it enters the module: the image then reads 0 for the name and does not call it.

## Libraries

A library comes to a program in one of two ways: with it, in one module, or as it runs, as a module of its own.

### A library that is merged

An image that needs others, such as a C library, is translated with them into one module: each library lies after what
comes before it, at a multiple of 65536, and a name one of them defines is bound to it, the image's first. A name that
was linked with a version is bound to the definition of that version, where the library's names have versions. A name
that a library defines weakly and the image other than weakly is the image's for all of them. What runs before and after
each is in the arrays the image's dynamic section names, the libraries' first. A name none of them defines is imported
(M-5).

### A library that is opened

A program opens a library as it runs (`oki_open`, which `dlopen` is made of). An image without an entry is translated
as such a library: a module that can be placed anywhere in the memory of a program that is there already. Each engine
thread of the program has an instance of each, made when a call first goes there.

| | |
|---|---|
| M-22 | The module's addresses, those of `okbc.base`, `okbc.end` and every section included, are counted from where the library is placed, and the runner says where that is: `okbc.at`, an imported constant (`i64`), a multiple of 262144. What the library takes, `okbc.end` bytes from there, is the runner's to provide, as zeros, and no other image lies in the same 262144 bytes. The first 65536 of them hold nothing of the library and are the runner's own. |
| M-23 | The library and the program share what an engine thread has: the library imports `okbc.images`, `okbc.leave` and `okbc.copy`, which the program exports (a table of functions; the tags of M-13 and M-20), beside the memory, `okbc.room`, `okbc.deeper`, `okbc.reach` and the functions `kal.…` that it asks for, as a program does (M-5). |
| M-24 | The first instance (`okbc.started` 0) writes the library's data. The runner then completes it, before anything runs: to each word (`i64`) named in the custom section `okbc.moved` it adds `okbc.at`; to each word listed under `bound` it adds the address of the definition of that name, which it looks for as a loader does: in the images the library needs, in the program, and in those opened for everybody; of a `version`, where the definitions have any. What an image defines weakly and the program other than weakly is the program's. A name nobody defines refuses the library, or, where it is `weak`, leaves 0. A name with `own` is one the library defines weakly itself: where the program defines it other than weakly the program's address is added, and otherwise `okbc.at` + `own`. |
| M-25 | The images of a program are numbered: the program is 0, and a library has a number from 1 to 65535 under which no engine thread still has an instance of another. The runner writes the number (`u16`, the lowest byte first) for each 262144 bytes that a library takes, at 32768 + 2 × ⌊address / 262144⌋, once it is complete, and 0 there when it is gone. |
| M-26 | A call through an address that the calling module does not have goes by the number of the image that lies there: to the function in `okbc.images` at that number, which is the `okbc.arrive` of the instance that this thread has of it. Where the table has none there, the module calls the import `okbc.reach(number: i32)`, in which the runner makes the instance, lengthens the table where it is short and puts the `okbc.arrive` in. |
| M-27 | `okbc.enter` of the program enters a function of a library by its address as it does one of the program. So are the library's initialisers and finalisers called, which its dynamic section names; the runner calls the initialisers when what the library needs has been initialised. |
| M-28 | A program translated from an image that imports `oki_open` may open libraries: the custom section says `opens`, and the module imports `okbc.reach` and has the exports of M-23. So may one whose image needs libraries that it was not translated with: it has `needed` and `bound` as a library has, with addresses of the program, and the runner opens what it needs and binds the names before anything of the program runs. The names others may bind to are in the custom section `okbc.names` of the program and of each library: `{"names": {name: address, …}, "weak": [name, …]}`, a name that has a version also as `name@version`, and those defined weakly once more under `weak`. |

`kal_space_start` is the program's: a library that asks for it is bound to the program's function of that name. A copy
of the program has the libraries in the memory that was copied, and its instances of them are made as they are
called. `setjmp` is known by its name where it is another image's.

## Code that a program writes

A program may write code as it runs, into memory it has of `openkal.exec`. That code is not in the image. It is
translated where it is gone to, by who runs the program or by what that asks: okbc is given the bytes, the address they
lie at and the one they are entered at, and translates what that leads to. The module comes to the program as an
opened library does, and M-22 to M-28 hold for it but for the following.

| | |
|---|---|
| M-30 | Its addresses are those of the memory: `okbc.at` is 0. It brings nothing to the memory, and reads there what the program reads of its code. Its custom section has `written`, a list of the address it is entered at, and `read`, the code it was made of, and neither `library`, `needed` nor `bound`. |
| M-31 | The memory lies in parts of 262144 bytes that hold nothing else, and the runner writes their number (M-25) when it gives the memory to the program. What `okbc.reach` puts in the table for that number is any module made of that code. One made without an entry has no function, and serves for every such number. |
| M-32 | Where such a module is called at an address it does not have, or after code has changed, it calls the import `okbc.absent(address: i64)`. The runner puts in `okbc.images`, at the number of that part, the `okbc.arrive` of a module that is entered there and was made of the code as it is, and has one made where there is none. The module then makes the call again. The code has to be published (`kal_exec_publish`) by then; a runner that has nothing for the address ends the program. |
| M-33 | Code may change. The word (`i32`) at 108 counts the changes: every module adds to it where the program executes `IC IVAU`, which a processor asks for before code that was written anew is run, and the runner where memory is published again. A module of written code imports `okbc.since`, a mutable global (`i32`) of each instance, and holds while that is what the word is. The runner reads the word, compares the bytes named under `read` with those the module was made of, and sets the global to what it read. Who is in such code as it changes goes on in what it was. Memory that is given back takes the number 0 (M-25), and is given out again under another. |

A program translated from an image that imports `kal_exec_publish` or `kal_exec_publish_part` has what M-28 says of one
that opens libraries.

Nothing says of such code where its functions are or what its parts keep for each other. What an entry leads to is
therefore one function: a call within the code is a jump, and a return or a jump through a register goes to the place of
the code that the address is, of those behind its calls and those whose address the code makes, or else out. What is gone
to by an address finds in the memory below the stack pointer the registers that a call does not hand over, where it takes
any; so the entry of libffi's callbacks finds x17. A part that is called within the code and jumps to a place of the code
that is not known to be one ends the program.

## How it is entered

| | |
|---|---|
| M-9 | `okbc.enter(address: i64, first: i64, second: i64, stack: i64, thread: i64) → i64` calls the function of the image at `address` with `first` and `second` as its first two arguments, its stack ending at `stack` and `thread` in the processor's thread register. A walk of the stack from within ends at this call. |
| M-10 | `okbc.entry`, an exported constant (`i64`), is the address of the image's entry, 0 where it has none. |
| M-11 | A task that openkal starts is a second instance over the same memory, entered at the task's function. |
| M-19 | `okbc.thread`, an exported mutable global (`i64`), is the instance's thread register as it stands. A runner that starts a context with the caller's register, as `kal_space_start` does, reads it in the calling instance and gives it to `okbc.enter` in the new one. |
| M-12 | Each function the image exports by name is exported as `okbc.export.<name>`, of the type (`i64` × 8, `i64`) → `i64`: eight arguments and the stack pointer, the thread register as last given to `okbc.enter`. It is how a library's functions are called. |

## Leaving from the middle

| | |
|---|---|
| M-13 | A jump that leaves activations and goes into one that is still there (`longjmp`, the last instruction of an unwinder) is thrown as a WebAssembly exception of the module's first tag, `(i64, i64, i64, i64)`: the address, the stack pointer and two words. The function that can be come back into catches it. The form is that of `try` and `catch`, which every engine with threads and SIMD takes, that of iOS 18 among them; `exnref` is not used. |
| M-14 | An exception that leaves `okbc.enter` or an export means that the program went to where no activation can be come back into, or made anew (M-20): the runner ends it. |
| M-20 | An image that imports `kal_space_start` can begin a copy of itself, on whose engine stack none of the caller's activations are. The call that begins one therefore leaves every activation as an exception of the module's second tag, `(i64)`, and each function beneath which a copy may be begun writes, as that passes, a record of what it holds below the program's stack pointer. `okbc.enter`, or the export that was called, catches it, asks the runner for the copy, and makes the activations anew from the records, the outermost first, each going on behind the call it was in, with what the runner gave. The copy begins at the address the program has of `kal_space_start`, which `okbc.enter` takes for itself: it calls what the program named, and where that leaves for a caller (`longjmp`), the activations up to that one are made anew and the jump is made from above it. A runner does nothing for it: it begins the copy as it begins a task (M-11), over the copy of the memory, with `okbc.started` not 0 and the caller's thread register (M-19). The records need that much memory free below the stack pointer of the call: for each function on the way, at most 8 bytes for each register a call keeps and 24 more. A copy begun by a copy before it has left for a caller does not have those callers. A module translated to make no copies answers `kal_space_start` itself with `kal_err_not_supported` and never calls the runner's. |

## Stopping a program that computes

Engines differ in whether a worker that is told to end stops computing: Firefox stops it at once, Chromium after two
seconds, and WebKit not at all while it is in a loop of WebAssembly. A module therefore looks by itself.

| | |
|---|---|
| M-21 | The module reads the word (`i32`) at the address `stop` of its memory, which the custom section names, at each turn of every loop. Where it is not 0, the instance traps (`unreachable`). The runner writes it to end the program: every instance over that memory which computes traps within one turn, and one that waits in a call of the runner's is the runner's to end. The address is among the first 65536 bytes, where nothing of the image lies, and a runner that gives the memory to another program writes 0 there first. |
| M-29 | A module made from a program of Linux can be told that the program is asked for something, as by an interruption typed at its terminal. The custom section then names a second word, `asked`, 4 bytes before `stop`, and the module imports a mutable global `okbc.main` (`i32`), which the runner keeps at 1 while the program's main thread runs in the instance, and at 0 otherwise. The runner writes 1 to the word once it has told the program in openkal's way (`kal_process_stop_requested`). The main thread finds it at the next turn of a loop, writes 0, and calls its C library there, which runs the handler the program has for it; a handler may return into the loop or leave it. A loop of a few instructions that calls nothing does not look, but for one that looks at one place of the memory at every turn. What waits in a call of the runner's finds the request by itself. While a handler runs so, `kal_space_start` answers `kal_err_not_supported`. |

## Calls deeper than a thread

An engine gives a thread a stack of its own size, which no interface names; in WebKit on Apple's systems a worker has
512 KB. A program is not held to it: where a thread's stack runs short, a call is made on another.

| | |
|---|---|
| M-15 | The module imports a mutable global `okbc.room` (`i32`): the bytes of engine stack that the runner says this instance's thread still has. The module reads it when it is instantiated and each time `okbc.continue` is entered, counts from there in a global of its own, and does not write it. A function that can be on a cycle of calls takes from it on entry what it costs, and gives it back on every way out, an exception it catches among them. The cost is counted as the engine's first tier lays a frame out, 16 bytes for each parameter, local and operand at its deepest and 128 more, of the function and of the chain of calls under it that keeps no account. |
| M-16 | `okbc.least`, an exported constant (`i32`), is at least the most any one function takes. A runner gives each instance no less, or a call would be handed on for ever. |
| M-17 | Where less is left than a function takes, it is not entered: its call is written to a block on the program's stack, 768 bytes below the stack pointer, under what code may have put there for what it goes on to (M-30), and the import `okbc.deeper(block: i64)` is called. The runner has the export `okbc.continue(block: i64)` called in another instance over the same memory, on another thread, with that instance's own room, and returns from `okbc.deeper` once that has returned. |
| M-18 | What the block holds is okbc's alone; the runner needs its address and nothing else. It is the same for every module of one translation, since a call of a library is continued by way of the program's module. An exception by which the continued call is left (M-13, M-20) is kept in the block and thrown again where `okbc.deeper` returns. |

The program sees nothing of it: the memory, the stack pointer and the words of the task are the same.

## What it says of itself

A custom section `okbc` holds JSON:

| Key | Is |
|---|---|
| `format` | 1. A runner refuses a format it does not know. |
| `okbc` | the version of okbc |
| `translation` | the number of the translation (below); a module without it is of the first |
| `sha256` | of the image the module was made from, in hexadecimal |
| `base`, `end`, `entry` | the values of the exports of those names, so that the memory can be made before the module is instantiated |
| `stop` | the address of the word that stops the program (M-21); a module without it is ended with its worker alone |
| `asked` | the address of the word that says that the program is asked for something, where the module looks at it (M-29) |
| `imports` | the names imported as `kal.<name>` |
| `opens` | true where the program may open libraries (M-28) |
| `written` | of code that a program wrote: a list of the address it is entered at, empty where it has nothing (M-30); of the keys after this one only the next is there then |
| `read` | of the same: `[address, address, …]`, the beginning and the end of each part of the code it was made of |
| `library` | of a library that is opened: the name others need it by, which may be empty; a program does not have the key |
| `needed` | of such a library, and of a program that was translated without libraries it needs: their names |
| `bound` | of the same: `[{"name": …, "weak": true, "version": …, "own": address, "at": [address, …]}]`: the names of other images and the words their addresses are added to (M-24); `weak`, `version` and `own` only where there is such |
| `libraries` | `[{"name": …, "at": address, "sha256": …}]`: the libraries merged into the image, where each lies, its ELF header there as the image's is at `base`, and the digest of the image it was |
| `weak` | `[{"name": …, "at": [address, …]}]`: the names imported weakly and the words that hold their addresses |
| `needs` | what the engine must have beyond the core, threads and SIMD, each a word below |

| `needs` | The engine must | Made when |
|---|---|---|
| `fused-madd` | take relaxed SIMD and round `relaxed_madd` and `relaxed_nmadd` once, not twice. The runner tests this once. | okbc is given the feature `relaxed-simd` and the image multiplies and adds with one rounding |
| `wide-arithmetic` | take `i64.mul_wide_s` and `i64.mul_wide_u` | okbc is given the feature `wide-arithmetic` and the image takes the upper half of a product of 64 bits |

A runner whose engine lacks what is needed refuses the module; a module translated without the feature computes the
same results with what every engine has.

## Where a module is kept

A module that was made once is kept under a name that follows from the image, so that it can be made on another machine
and found without okbc:

    <SHA-256 of the image>-wasm32-<number of the translation>

The digest is of the whole `.oke`; of an image within an `.okb`, of that image. Of an image that was translated together
with libraries it is the SHA-256 of the image's digest followed by the digests of the libraries, 32 bytes each, in the
order they were given in. The module is that made without features and without flags but `--partial`, which changes
nothing of an image that is translated whole. `okbc --key <image>` prints the name, and `okbc_key` gives it.

The number is raised by each change of okbc after which an image comes out as other bytes; a case of okbc's holds the two
together. Modules of every number of this format run. A runner takes the highest it finds and may ask for one at least.
