# Design

okbc reads a program that is already built and writes the same program for another target. It has no source to go by:
what it knows is what the image keeps.

## Two forms

| | `.oke` | okir |
|---|---|---|
| is | an ok image: machine code for one processor | functions of typed values; no processor |
| passes between | front ends and back ends | the steps inside okbc |
| outside okbc | runs under `okrun`, is checked and signed by `okld` | not read by anything, not kept between versions |

A front end writes an image, so what it writes is run and seen to be right before any back end is asked. A back end
begins at an image, so it serves every front end. okir is one level lower: the decoder of a processor is written once,
and what follows does not know which it was.

```
a program linked with musl ─▶ image ─▶ decoder ─▶ okir ─▶ passes ─▶ okir ─▶ WebAssembly
                                                    │
                                                    └─▶ interpreter (the reference)
```

## A library and a command

The translator is a library: the bytes of an image and a target go in, the output's bytes and a report come out. It
reads no file, starts no process and asks nothing of the platform, uses the standard library and `libokld` alone, and
keeps nothing between calls. Several translations may run at once in one process. It has been built as an image and
translated by itself, and runs so in a page, where for the images of dirun and of xlings it writes the same bytes as
natively.

Its interface is C's, in [include/okbc.h](../include/okbc.h), as that of `libokld`: one request of flat data, one call,
and what it gives handed to two functions of the caller, one for each place that is not translated and one for the
output. The module `okbc` exports the same names, and beside them the translation as C++ sees it, which the C interface
is over; translating a part of an image has its place there and is refused as not supported.

The command is a thin layer over the C interface:

```
okbc <image> [--to wasm|okir] [-o FILE] [--partial] [--names] [--no-copies] [--places] [--quiet]
             [--progress] [--threads N] [--feature relaxed-simd|wide-arithmetic]
```

A function that cannot be translated traps at the place, and the command lists each with its reason; it writes no
output while there is one unless `--partial` is given. A trap that only an instruction of an extension the host does
not offer can reach (SVE, SME, MTE) does not hold the output back; the command counts such places in its summary line
and lists them under `--places`. `--quiet` leaves out the report where the output is written; what stops the output is
said either way. `--progress` shows how much of the work is done, in percent, on one line of the error stream that is
written over and gone at the end; the interface says the same by `progress` of its sink.

## A front end for programs of Linux

A program of Linux linked with musl is made into an image without being compiled again (`--to oke --with libokrt.okso`).
What it has stays where it is; written anew after it are the program headers, the note of the format, the search table
of its functions, its dynamic names, relocations and dynamic section, the front end's code, and the words that code
writes. What begins as zeros is in its memory alone, not in the image's file. It needs `libokrt`, openkal's C library
as a shared library, in musl's place.

A program built without tables of its frames records few of its functions. They are found by descent: what the data
points to, where direct calls and branches out of a function go, and the addresses of code its instructions make, but
for the base of a switch, over the sections of instructions. Where the program records a function with its extent, what
lies within is a place of that function and not a function of its own, but for what is entered from outside it, by a call
or a branch: a table of labels that an interpreter keeps in data points there. Alpine's Lua 5.4, built that way, is made into an image with its libraries
and translated (7,095 functions, 7.6 MB of module), and a script of closures, metatables, coroutines, patterns, sorts
and errors prints under Node what it prints natively.

The loader enters an image at a function of no parameters. The front end's gives `okrt_main` the program's way in,
which keeps the arguments and the environment and goes to the program's `_start`, as Linux would start it;
`__libc_start_main`, which `_start` calls, is the front end's and calls `main` with what was kept. A name the program
imports that no library exports, and not weakly, is a function of the image that fails with ENOSYS, and is reported;
`atexit`, which a C library may leave to the program's start files, is given over `__cxa_atexit`.

A library the program needs is made into an image in the same way: it starts nothing, and names itself or has neither an
entry nor a loader that it asks for, so no way in is made for it. Names are bound by the name alone and their versions are left out, which says the same where no name is defined
under two versions; an image that does is refused. git 2.56.1 of a distribution, with its libraries zlib and PCRE2, is
made into images and translated (11,578 functions, 15.8 MB of module, 12 s), and `init`, `add`, `commit`, `diff`, `log`
and `status` print under Node what they print natively, the names of the commits among it.

The image is then translated with the libraries it needs, given with `--with` once more: they and the image are one
module ([spec/module.md](spec/module.md), Libraries).

The library has some names that musl has under two only once (`__isoc99_sscanf`, `__xpg_strerror_r`): the second is
bound to it. `atexit` and `pthread_atfork`, which a C library leaves to the files each image begins with, are functions
of the front end's over `__cxa_atexit` and `__register_atfork`.

### What a program has of its system by its own instructions

An image has no storage of threads, no thread pointer of its own and no system calls. What the program has of them is
written anew, and a note says where (the last section of [spec/images.md](spec/images.md)).

What a thread has of one image's variables is its area: 16 bytes that the processor's ABI leaves to a system, then the
variables as the linker laid them out. An area is found with `pthread_getspecific` and made where the thread first asks
for it: memory of openkal's (`kal_alloc`), for a program may have an allocator of its own that has such variables; the
data of `PT_TLS` copied, the rest zero. It is given back in the last round of the thread's destructors, which may use
the variables until then. Code comes to a variable in one of three ways.

- At an offset from the thread pointer that stands in the code (local-exec: a program's own) or in a word of the image
  (initial-exec: an allocator's). The thread pointer that such an image reads is then the beginning of its area. Each
  `mrs` of it is made a branch to five instructions that find the area, leave everything else as it was, and go back.
- Through a descriptor (`R_AARCH64_TLSDESC`), as libraries are built: a function and an argument, the function called
  keeping every register but x0, x30 and the flags, which gives the variable's offset from the thread pointer. The
  function is the front end's own, by a relocation like any other, and the argument the variable's offset in the area.
- A variable of another image, by a name. An image offers each variable that others may name as a function that gives
  its address, `okbc.thread.` and the variable's name. A program that has another's variable at a fixed offset, as every
  one that uses `std::call_once` has two of libstdc++'s, has room for it in its own area and offers it itself; a
  library's offer is weak and gives way to that. This takes that the variable begins as zeros.

A system call (`svc`) is the C library's `syscall` instead, with the error as the system gives it. Most programs of
Rust make some calls so.

Refused, with the reason: a library that has another image's variable at a fixed offset, such a variable that begins
with a value, `__tls_get_addr`, and a program with thread-local variables that sets the thread pointer itself.

A translation reads each replaced instruction as what it was. The thread's area is a word of the task
([spec/okir.md](spec/okir.md)), asked for once; reading the thread pointer is then reading that word, and a
descriptor's call a sum. Translated as the calls they are, of functions that keep every register in memory, they take
half of Python's time: its calls, attributes, strings, errors and lists are 2.6 to 4 times as fast this way.

A linker moves an instruction out of line to go round an erratum of a processor (843419, 835769): a branch to the
instruction and a branch back. It is read where it was.

### A program linked statically

A program linked statically holds its C library, and that library knows nothing beneath it but Linux. It is made into an
image over `libokrt` all the same: what the program calls stays its own, and what that asks of Linux goes to `libokrt`.

- It is begun as Linux begins a program. The front end's way in lays the arguments, the environment and what Linux tells
  a program of itself (its headers, its entry, the size of a page, 16 random bytes) on the stack, and goes to `_start`.
  The program's library relocates itself as it begins; a loader has done so, and the dynamic section it reads says that
  there is nothing to relocate.
- The thread pointer is the program's. The register of a processor belongs to the system there, so the front end's
  functions keep the pointer in the thread's area, and each instruction that reads or sets it goes by them. A translation
  has a word of the task for the register, and reads the instructions as they were.
- A thread is one of `libokrt`. musl makes one by `clone`, in one function, which leaves on the new stack what the thread
  is to call. The front end knows the function by that form; the thread takes its function from the stack, says its
  number, for which the caller waits, and goes to that stack. Where it ends it goes back to the stack of `libokrt`, gives
  up the other if it was asked to while it stood on it, and clears the word that musl waits for.
- A `clone` that shares the memory while its caller waits is a copy of the process, as `fork` makes one: `vfork` and
  `posix_spawn` are content with it. The copy stays on the stack it has, for the one it is given may be too small: a
  system call takes the kernel's stack on Linux, and the caller's here.
- The process may be copied beneath any system call, by a handler of a signal too, and the instruction keeps every
  register but x0, where a call keeps a few. What the code behind it reads of the others is kept in the memory, where a
  copy finds it ([A copy of the program](#a-copy-of-the-program)).

Most programs that are published so were linked to lie at one address. Their code and data hold addresses that nothing
marks, so they cannot lie elsewhere. Their headers are written anew with addresses counted from the lowest, and the
image's note says where it has to lie. A translation has the choice of the place and takes that one. A loader has not:
there the image says that it cannot run, and ends with 126. Which words are addresses of functions has to be told from
their values, and the last letters of a name often read as an address of the code: one is taken for a function's where
none of the functions that are known goes on into what it names.

| Linked statically | |
|---|---|
| Alpine's busybox and apk (C, anywhere) | 7,907 and 20,327 functions, 9.1 and 17.3 MB of module |
| fd, ripgrep, bat, sd, just, uutils, as their projects publish them (Rust, at one address) | 7,251 to 13,125 functions, 11.5 to 31.1 MB of module |

Nothing in them is left untranslated. Over `libokrt` 1.0.5 they print what they print natively, ripgrep and fd with many
threads, but for just, which asks for a handler of SIGQUIT and ends. A C++ program with exceptions, which hold their own
unwinder then, and with threads does so too.

A program linked statically with another C library is refused, for it begins threads in a way of its own: glibc's, and
the run-time library of Go.

## A library that is opened

A library that the program opens as it runs (`dlopen`) is an image of its own, a `.so` made into one by `--to oke`, and
is translated by itself ([spec/module.md](spec/module.md), M-22 to M-28). Its translation does not depend on the program:
it is made once, kept under the library's own digest and used by every program.

- Its addresses are counted from where it is placed, an imported constant. An instance of a module has one place, so a
  second placement is a second instance of the same compiled module.
- The words of a task that a module keeps in globals (the vector arguments beyond the first, the frame, the link) are
  each module's own, and are handed over where a call goes from one image into another. Shared by all modules, which an
  engine takes as exported globals, they made programs slower that open nothing: by 5 to 58 % in WebKit and by 7 to 29 %
  in Firefox.
- A call through a pointer looks the address up in the map of its own image, as before. What is not there goes through
  one more function, which finds the image in a table by the address; so a program pays nothing for libraries until it
  calls one.
- A jump out of activations goes through both (C++ exceptions, `longjmp`): the exception of WebAssembly is one tag,
  which the program exports.

Opening a library that the worker has compiled takes 0.2 to 0.6 ms in Node. Python 3.15 of Alpine Linux with 58
extension modules, each translated by itself, begins and imports ten of them in 190 ms the first time and in 67 to 90 ms
later.

## Code that a program writes

A program may write code as it runs: an entry for each callback, as libffi does, or what a regular expression or a
function of a script compiles to. It is there only then, and is translated then, where the program first goes to it
([spec/module.md](spec/module.md), M-30 to M-33). Who runs the program gives okbc the bytes and the address, and a module
comes back that is a library of a kind: it has an instance for each thread, is called through the table of the images, and
calls through it.

- What is translated is what the address leads to, and no more: a compiler that writes code keeps much of it that is
  never gone to, and other things among it. So nothing has to say where its functions are.
- All of it is one function. The parts a compiler writes call each other as it likes: with every register live, and with
  the address to come back to anywhere. A call within is therefore a jump, and a return looks for its address among the
  places the code comes back to, halving them each time, in one block for all of them.
- What it goes to beside is called by its address, as from an image. The registers that no call hands over lie below the
  stack pointer then, for the entry of a callback, or for a place of the code that was not seen to be one.
- A module of it has no data and no map of addresses.
- Code is written where other code was. A processor is asked to forget it then, by an instruction (`IC IVAU`), and a
  module counts that in a word. Where the count is another than when a module was last known to hold, its runner
  compares the bytes that it was made of.

A module of a small function takes 1 ms to make and has 3.5 KB, most of it what every module has. Run so in a page, by way
of a trial of its C library, the compiler of PCRE2 10.49 passes that library's own tests, with characters of 8, 16 and 32
bits; and over 36 MB of text GNU grep takes 1.4 to 1.9 times as long with it as natively, and 3 to 23 times as long
without. What is not there yet: the switches of an interpreter, whose cases are entered one by one.

## One output

The output depends on the image and the options only: the same bytes whichever compiler built okbc, whatever it
runs on, natively or as WebAssembly itself, and however many threads it works on. C++ leaves the order in which the arguments of one call are made to the
compiler, and okbc makes operations as arguments; before anything is written, the operations of each block are put in an
order that follows from what the function computes alone. Nothing is iterated whose order a library chooses.

## Threads

The work over the functions of a large image is shared among threads: the two readings of them, the writing of their
bodies, and the runs that find what convention each keeps. `--threads` and the request's `threads` say how many; by
default it is one where the image's code is under 512 KB, else the machine's number, at most 8, and where a thread
cannot be made the work goes on with those there are. What is done at once writes only what is its own. What is put
together is taken in the functions' order: where what a function keeps in the memory lies is summed once those before
it are read, and the module's table of types holds its signatures before the first body is written. The conventions
are found level by level of the calls, the functions of one level at once on what was found before it. A thread holds
one function at a time, and at most 512 finished ones wait their turn. No function takes more of a thread's stack for
having more blocks: its blocks are written from a list of what is to be written next. The largest image translated so
far, of 28,228 functions, takes less than 128 KB of it.

## Parts

| Module | Reads | Writes |
|---|---|---|
| `okbc.image` | the bytes of an image, by `libokld` | its memory, functions, imports, pointers and landing pads; or why it is refused |
| `okbc.aarch64` | a function's instructions | okir |
| `okbc.ir` | | okir itself: definition, text, verifier, interpreter |
| `okbc.pass` | okir | okir that does the same with less |
| `okbc.wasm` | okir | a WebAssembly module ([spec/module.md](spec/module.md)) |

What passes between two parts is flat data and names nothing of C++ but its layout; no part keeps state another can
see. A part can therefore become a plugin without being written again. The verifier runs after decoding and after
every pass; a module that does not hold is reported as a fault of okbc, not written.

A function is read, rewritten and written by itself. The image's functions are gone through twice: once for what the
whole module needs of each (what it reads of what it is given, what it keeps in the memory), and once to write it.
What is held of a function between the two is that and, once written, the bytes of its body.

## From registers to values

A decoder meets registers; okir has none. Each block takes as parameters the registers that are read in it or after it
before they are written, as wide as they are read: a register of which only the lower half is read on is an `i32`. A
parameter that is given the same value on every way in is then taken out.

Flags are not values either. The decoder remembers which two operands the flags are of, and makes the comparison where
a condition is asked.

## Functions and calls

Inside the module a function has one signature: `x0`–`x8` and the stack pointer in, `x0` and `x1` out. The registers a
callee keeps for its caller stay with the caller, and what a callee stores of them is not looked at, but where the
program can begin a copy of itself (below). What the
processor's convention keeps elsewhere is words of a task (`slot.get`, `slot.set`): the thread pointer, the vector
registers that pass arguments and results, the frame pointer and link register, and the exclusive monitor. A vector
word is not written with what it holds already, and the frame's words are written before a direct call only where the
function called reads them.

Over the whole module each function is then narrowed to what it reads and what some caller uses. That is done where the
shorter calls save more than the function that keeps it callable through an address costs, and in every function that
calls itself, directly or through others, where each parameter less is a shallower frame at every level.

A call through an address goes through a table with one element for each function, in the order of their addresses. A
map in the module's memory gives the element for an address: a bit for every four bytes of code and, for each word of
bits, the number of those below it. An address where no function begins traps. The imports take eight arguments and the
stack pointer.

## Functions that keep no convention

A compiler's outliner moves a run of instructions that several functions have into a function of its own, which keeps
no calling convention: it may read any register of its caller, leave the flags or `x19` changed, and reach the
caller's frame. LLVM does this where it builds for size, and its linker in some functions of a program built for
speed. Translated as ordinary functions they would be wrong without saying so.

okbc finds them by what they do, not by their names, which a stripped image does not have. Over the whole image it
runs every function on what its registers hold, taking what it calls at their word, until nothing is added. A function
keeps no convention where a value it was entered with in a register a call does not pass reaches memory, an address, a
condition or a result, or where it returns with `x19`–`x29`, the stack pointer or `v8`–`v15` changed. A run of
instructions that only leaves values behind is found from the caller's side: something it left in a register that a
call does not give back is read after the call. After a run, a later call may take such a register as an argument where
the function called reads it before writing it, and a call through an address may take any.

A function found so that is one straight run of at most 256 instructions is put in at each direct call and branch that
reaches it, where `ret` is what follows the call; runs that call others have those put in, to eight deep.

Assembly written by hand keeps no convention in more ways. A part with a loop is called with its state in any
registers; a function ends where the next begins and goes on into it; a part takes back from the frame what the part
before it saved, and takes the frame down. Such a function is handed its registers through the memory. Every register
that it, or a function it goes on to, reads or writes has a place in a record of 768 bytes that ends at the stack
pointer, where no function has anything. The caller writes them there before the call, the function reads them where
it begins and writes them where it returns, and the caller takes them back. Registers that pass arguments come as
arguments do, so that the function can be called through an address as well. A function that goes on to another leaves
the writing to it, and that one is handed all that the first is. Where a part takes down a frame that it did not
make, the stack pointer of its caller moves by as much. A copy of the program (`fork`) that begins beneath such a
function takes the registers back in the same way.

Refused, at the place, which traps (T-7 of [spec/images.md](spec/images.md)): a function that keeps no convention and
saves an activation, has a landing pad, or moves the stack pointer by more on one way than on another; and, in a
program that makes copies of itself, one that goes on to where it is not handed what it was.

Of a single run what is found is so, for it has one way through it, and an outliner makes nothing else. A function
with branches is followed on every way through it, taken or not: compiled code reads a register it has not written on
a way that is never taken. So such a function is proved to break the convention only by what it reads before its first
branch and by a register it changes without saving it. What else is found of it cannot be told; it is taken to keep the
convention there, and the number of such functions is reported. What a function is proved to read and to change, one
that calls it reads and changes as well, up to the one that saves the register.

In an image with no such functions a few small ones are put in as well: one that leaves a value in a register that a
later call, one through an address above all, might take as an argument. That is exact and costs a few bytes.

## Jumps through a register

A jump through a register goes where the program computed, as on the processor. What okbc has to say before it is which
places of the function that may be. A function with such a jump is read along every way it goes, the ways back and those
of its switches among them, until nothing is added. What a register or a word of the frame holds at a place is what it
holds on every way there, and an index is bounded where every way bounds it. Nothing is taken from the order the
instructions stand in, and nothing is guessed. The jumps are written as `br_table` over places: a place that was not
found traps at the jump, and is never taken for another.

- A switch, a base plus an entry read from a table at an index, goes to the entries of its table for the values the
  index can take: every way bounds the index, by a comparison and its branch, an addition that carried, a mask or a
  number. Where the ways have different tables, the places of all of them are taken: a way computes one of those, and
  the others are never come to.
- A switch upon a value that the compiler knew to be one of its cases has no bound in the code, or only what the bytes
  of the value can hold. Its table then says how long it is: it ends where something else begins that the code has the
  address of, or before the first entry that leads out of the function. An entry too many is a place more that is
  never come to.
- Where some of the ways to a switch have the address of its table and the others say nothing of it, it is that one.
- An address that is one of a few the function makes goes to those places.
- Any other address, one read from a table of labels kept in data or from memory, goes to whichever of the places that
  may be jumped to it is, by a map of them: those marked `bti j`, those the function's own instructions make the address
  of (the base of a switch, used up by its own addition, apart) and those the image's data points at. Outside the
  function it is a call that is the last thing done; with no such place, every such jump is. Where a function has
  several such jumps they go by one block that holds the map.

Where a switch's places are not found (a table without an end, a table not found, a base that is one of several, an
entry outside the function), or the address is worked out from a base with no table, a function with marked places goes
by the map of those; a function without marks is listed (T-5) and traps there.

Three things are taken as given. A call writes what the function called and those it goes to write, and a call through a
register or of an import any register a call need not keep. A call comes back only where the function called can, which
is found over the whole image (`kal_exit` and `kal_abort` do not). What a function keeps in its frame is written by its
own stores into it and, once the frame's address has been anywhere but in `sp`, `x29` and as the base of a load or a
store, by any call and by any store whose place is not known: after those only the addresses of the image's data that
lie in no function, where tables lie, are taken to stand. A word of the frame that is read holds what was read until
something writes it.

## Blocks and loops

WebAssembly has no jumps, only blocks and loops. They are written along the dominator tree (N. Ramsey, "Beyond
Relooper", 2022). A loop that is entered at two places, which optimizing compilers do write, is first given one way in.
An engine takes at most 65,535 ways into a block and 65,520 entries in a `br_table`; what would have more goes through
blocks between.

Each loop begins with a check of one word of the program's memory, by which the runner stops it (M-21 of
[spec/module.md](spec/module.md)): a load, a comparison and a branch. What it costs in loops of a few instructions, as
the time with it over the time without:

| Loop | WebKit 27.2 | Chromium 159 | Firefox 159 |
|---|---|---|---|
| CRC-32 by a table | 1.00 | 1.01 | 1.00 |
| the length of a string, byte by byte | 1.05 | 1.16 | 1.12 |
| a sum of 32-bit numbers, one by one | 1.00 | 1.15 | 1.21 |
| the same by vectors | 1.01 | 1.07 | 1.10 |
| matches sought by a table of hashes | 0.97 | 1.08 | 1.05 |
| a chain of loads, each at what the one before gave | 1.00 | 1.00 | 1.01 |
| a product of matrices | 0.98 | 1.00 | 1.01 |
| sorting by insertion | 1.13 | 1.21 | 1.17 |

Counting the turns in a local and reading the word at every 65,536th was tried: as fast in Firefox, and up to 1.69 times
the time in WebKit. The module of clangd is 3.9 % larger with the checks.

A C library over openkal runs the handlers of signals where the program calls it, so a loop that calls nothing would
never hear that its program is asked to end: an interruption typed while Python computes. A module made from a program of
Linux therefore looks at a second word beside the first, both by one load, and calls its C library at the head of the
loop (M-29). With a call there an engine keeps what the loop has in registers for it, which makes loops of a few
instructions up to 2.4 times as slow; they look at the first word alone, as do all loops of the C library itself, whose
state may be half made. What is left are loops with another loop or a call inside, and those that read one place of the
memory at every turn, which is what waits to be told: `while (!stop) ++n;`. Of the loops in the table, sorting by
insertion takes 18 % longer in WebKit than with the first word alone, and no other more than 8 % in any of the three.

## Leaving from the middle

`setjmp` and `longjmp`, C++ exceptions, thread exit and a walk of the stack leave activations or come back into one.
The image shows where: after a call of a function that saves the registers, and at the landing pads that its unwinding
tables name. A function with such places catches the module's one exception ([spec/module.md](spec/module.md), M-13)
and begins again at the place, keeping the registers a call keeps as variables. The instruction that leaves is known by
the stack pointer: it was read from memory with the target, as `longjmp` and LLVM's unwinder do, or moved by an amount
that only a register tells, as GCC's does, and then it leaves where that amount is not 0. The frame pointer and the return address
are handed on as words of the task only where the image has landing pads or a function that saves every register, as an
unwinder's does, so that a walk of the frames of the stack finds them.

musl's `sigsetjmp` hands its caller's activation on: it makes no frame, calls `setjmp`, and with it every later return
goes on behind that call, when `sigsetjmp` itself has long returned; its last instructions take the return address
back from the buffer and restore the mask of signals. Such a function is known by that form. `setjmp` is put into it,
so that the register those instructions go by is in the buffer, and a way out that leads behind the call runs them
where it leaves, with the stack pointer where it is to be, and leaves then for the address they give.

The exceptions are those of the older form of WebAssembly (`try` and `catch`), which every engine with threads and SIMD
takes, iOS 18 among them.

## A copy of the program

An image that imports `kal_space_start` can begin a copy of itself; `fork` is made of it. The copy has the memory and
none of the activations on the engine's stack: it is entered as a task is, leaves for the place that was saved before it
was made (`longjmp`), and from there returns through callers that are not there. The module therefore writes the
activations down at the moment a copy is begun and makes them anew ([spec/module.md](spec/module.md), M-20). Until
then a function does nothing for a copy but note which call it is in.

- The call that begins a copy leaves every activation as an exception of a tag of its own. A function beneath which a
  copy may be begun has its body in one `try`; as the exception passes, it writes a record below the program's stack
  pointer — which call it was in, the registers it keeps, what was kept at calls of `setjmp` — and throws it on.
- Before each such call a function says which call it is, a constant in a local. The values of the registers are
  allocated to the locals the record takes them from where they can be, so that few calls set one. A register that
  is one constant at every call is not in the record.
- `okbc.enter` catches the exception, asks the runner for the copy and makes the activations anew from the records,
  the outermost first: each function begins by reading a word that says whether it is to be made anew, takes back
  what its record holds, has the next one made anew in the same way, and goes on behind its call with what that
  gives. The program that began the copy and the copy go this same way; the copy only where it leaves for a caller,
  up to that caller.
- A loop with a call inside is entered at its head by what goes on behind that call, which the head is told; so every
  loop keeps the one way in that it has.
- Which functions: a copy may be begun beneath a call if what is called calls `kal_space_start`, calls or goes through a
  register, or calls or goes to what does. A call through a register may reach any function whose address the
  program takes, so that a large C++ program has few functions left out (6,769 of clangd's 59,781, the leaves among
  them); those left out keep the modules of the conformance suite, busybox, git and the C++ program 3 to 7 % smaller.

An image that does not import `kal_space_start` is translated without any of this, and so is every image with
`--no-copies` (`OKBC_NO_COPIES`), for a program known never to copy itself: the module then answers the call with
`kal_err_not_supported`.

## Floating point, vectors and atomics

A NEON instruction becomes one instruction of WebAssembly's 128 bits where there is one with the same meaning, and a
short sequence otherwise. What has no instruction is a function of the module: the AES S-box, PMULL, CRC32, the
bit and byte reversals and the upper half of a product.

A fused multiply-add is one rounding, which WebAssembly has no instruction for that every engine must round once. By
default the result is computed exactly: of singles, four lanes at once in doubles, rounded to odd first only where two
roundings could differ; of doubles, in integers. With `relaxed-simd` it is one instruction, and the module says it
`needs` `fused-madd` (spec/module.md); `wide-arithmetic` likewise for the upper half of a product.

A load-exclusive and store-exclusive pair is a monitor of the address and value and a compare-and-swap; the pairs of 16
bytes, and compare-and-swap of 16 bytes, are done under a lock word in memory. A task that openkal starts is a second
instance over the same memory.

## Right and fast

| Held to | By |
|---|---|
| the decoder | qemu-aarch64 running the same instructions on the same registers, flags, vectors and memory |
| a back end | the interpreter: every pure operation of okir, run by it and by Node, leaves the same bytes |
| the whole | a program built twice, run by the emulated processor and translated: the same output (jumps, atomics, cryptography, deep recursions, copies of itself); zlib compresses to the bytes it compresses to natively |
| the front end | a program of Linux over a small C library, made into an image that `okld` accepts, translated and run |
| what reads images | a few images changed at random, thousands of times from fixed beginnings: each is refused or translated, with no fault, no loop without an end and not much memory |
| one output | two writings of a function come to one; a second build of okbc, named in `OKBC_OTHER`, writes the same bytes |

## Measured

A Linux x86-64 desktop; Node 26.7.0; WebKit 27.2; Firefox 159.0.

zlib 1.4 (aarch64, 80,408 bytes of code) is translated in 0.12 s into a module of 147,907 bytes (code section 102,553
bytes, 1.28 times the code). A file of 3.47 MB is compressed at level 6 to the same 445,120 bytes as natively:

| | compress | restore | CRC-32, ten times |
|---|---|---|---|
| translated, Node | 53 ms | 4.5 ms | 13.2 ms |
| for scale: zlib 1.3.1 built for x86-64, same processor | 41.5 ms | 4.1 ms | 4.3 ms |

`y += a * x` over 1 MiB of singles, 200 times, in Node:

| The image multiplies and adds | translated as | time |
|---|---|---|
| with two instructions | two | 5.5 ms |
| with one (`fmla`) | the exact result (the default) | 52 ms |
| with one (`fmla`) | `relaxed_madd` (`--feature relaxed-simd`) | 5.4 ms |

With each lane computed exactly by itself, in scalars, the same loop takes 149 ms; this is why the four are done at
once.

Levels of a recursion reached in a worker before the engine's stack ends, the function passing on three arguments that
it never reads and keeping five values over the call:

| | with the module's one signature | narrowed |
|---|---|---|
| WebKit 27.2 | 145,080 | 177,336 |
| Firefox 159.0 | 21,606 | 27,800 |

| Image | functions | code | module | code section ÷ code |
|---|---|---|---|---|
| the openkal conformance suite | 1,391 | 0.55 MB | 1.54 MB | 2.30 |
| a C++ program with exceptions | 19,841 | 12.1 MB | 55.8 MB | 4.18 |
| clangd | 59,781 | 42.4 MB | 130.7 MB | 2.69 |
| clang 23, built for speed with ThinLTO | 91,780 | 73.0 MB | 214.8 MB | 2.55 |

Time and peak memory by the number of threads:

| Image | code | 1 thread | 4 threads | 8 threads |
|---|---|---|---|---|
| dirun | 1.0 MB | 2.9 s, 49 MB | 0.86 s, 83 MB | 0.53 s, 103 MB |
| clangd | 42.4 MB | 169 s, 1.11 GB | 51 s, 1.38 GB | 36 s, 1.63 GB |
| clang | 73.0 MB | 269 s, 1.77 GB | 70 s, 2.15 GB | 45 s, 2.39 GB |

Of the time clangd takes on one thread, about 7 % is the analysis of conventions, 32 % the first reading of the
functions and 61 % the second, in which they are written.

Functions with branches of which the convention cannot be told, and which are taken to keep it: 3 of zlib's 145, none
of the conformance suite's, 18 of the C++ program's, 19 of dirun's 2,771, 687 of clangd's and 323 of clang's.

All four import `kal_space_start` through their C library, so their activations can be made anew. An image that does
not is translated without: these four would be 1.38, 38.7, 110.1 and 182.4 MB, the code section 2.02, 2.77, 2.21 and
2.11 times the code, and clangd is translated in 109 s on one thread. What making activations anew costs where a program
runs, of busybox with its C library merged in (6.41 MB without, 7.90 MB with), in Node, after the first run:

| | without | with |
|---|---|---|
| awk, a loop of 2,000,000 turns | 1.07 s | 1.31 s |
| awk, the recursion of Fibonacci, `f(21)` | 54 ms | 59 ms |
| the shell, a `while` of 20,000 turns | 63 ms | 76 ms |
| gzip -9 of 3.47 MB | 0.23 s | 0.23 s |

Of the 20.7 MB by which clangd's module is larger, the ways back into the functions (a loop entered at its head, the
merges behind a call) are 8.6 MB, the code that takes a record back about 4.4 MB, the values kept where the record takes
them 3.3 MB and the writing of the records 1.6 MB; the rest is what these do to the allocation of locals.

What the code section of the second is made of, without activations made anew:

| | share |
|---|---|
| reading and writing locals | 46 % |
| constants (addresses, immediates, return addresses handed on) | 19 % |
| blocks and branches | 9 % |
| loads and stores | 8 % |
| the words of a task and the account of the room | 5 % |
| calls | 3 % |
| vectors | 3 % |
| addresses cut to 32 bits | 3 % |
| the rest, arithmetic among it | 4 % |

An image of C with few calls comes to 1.3 times its code; C++ with many small functions, each call passing the module's
one signature and each frame recorded for an unwinder, to between two and three, and to between 2.7 and 4.2 where the
program can begin a copy of itself.

## Speed against WebAssembly from the source

Four loops written in C++ are built twice: as an aarch64 image, which is translated, and by clang 22 (`-O2`, 128-bit
vectors) as wasm32. In Node, after the first call:

| Loop | translated | from the source | ratio |
|---|---|---|---|
| a lexer's scan and a table of the identifiers' hashes | 450 ms | 409 ms | 1.10 |
| numbers written into a buffered stream by small functions | 319 ms | 292 ms | 1.09 |
| SHA-1 of 1 MiB | 357 ms | 295 ms | 1.21 |
| a tree of nodes of four classes, walked by virtual calls | 389 ms | 242 ms | 1.61 |

This is what the translation itself costs: a tenth to a fifth for loops and direct calls, and three fifths for calls
through an address. The rest of the distance to native code is WebAssembly's and the engine's.

clangd, on a file of 100,000 lines, takes 2.74 s from a change to the diagnostics and highlighting that follow it,
translated, in Node, and 1.40 s natively: 1.96 times. 1.5 times and a module under 80 MB were aimed at; neither is
reached. These figures are of a translation that makes no copies (`--no-copies`). clangd's C library imports
`kal_space_start`, though clangd makes none, and translated so as to make them a change takes 3.3 s where the same run
takes 2.8 s without, 16 % more: 2.4 times native. Opening the file takes 4.8 s where it takes 3.8 s. The time is in
the ways back into the functions, about two fifths of it, and in the records, about a quarter; with the engine's
inlining off the difference stays.

What was measured on that session:

| | seconds per change |
|---|---|
| as translated | 2.74 |
| the engine's baseline compiler alone | 7.2 |
| the engine's optimizing compiler from the start | 3.2 |
| no inlining by the engine | 3.10 |
| no function narrowed, or every function | within 2 % |
| no account of the engine's stack (calls are then not handed on) | 3 % less |
| the look-up of an address by one load, and no account of the stack (47 MB more module) | 2.57 |

The time falls by 6 % from the second change to the tenth and is flat from the fifth. The rows on the engine's two
compilers and on narrowing were measured before the look-up was shortened, against 2.83 s. No one item of the list makes
up the difference to native code.

Two changes are not made:

- `x4`–`x8` as words of a task, not as parameters. The signature has then five parameters, all of which the engine
  passes in registers, and a function's body is smaller, so that more of them are inlined. A register that the code has
  not set since a call through an address need not be written. The code section of clangd is estimated 10 MB smaller;
  the effect on time is not measured.
- A function's address is 64 bits wide and its upper half is zero. An image's relocations and address constants could
  carry the table's element there, so that a call through an address needs no look-up, the look-up kept for an address
  whose upper half is zero. It takes care wherever a code address is compared or taken apart, the unwinder among them.

## Limits

Signals are what the C library under the program makes of openkal: a program hears what it is asked for, its children's
ends and its own alarms. A signal to another thread does not end what that thread waits in, and so neither does
`pthread_cancel`.

Code that a program writes as it runs is translated where its runner asks for it, and where the program has the memory of
openkal (`kal_exec_alloc`, `kal_exec_publish`); the C library under programs of Linux does not give such memory yet. An
image that does not keep what [spec/images.md](spec/images.md) asks for is not translated. Instructions of SVE, SME and MTE trap.
