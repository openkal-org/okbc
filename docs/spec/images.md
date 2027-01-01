# Images that can be translated

okbc takes an image of aarch64 that holds to the rules below. It looks at each before it translates, and refuses an
image that breaks one, naming the rule and the place. It does not guess.

| | Rule | Known by |
|---|---|---|
| T-1 | Every function's first instruction is recorded | the search table of `.eh_frame_hdr` |
| T-2 | Every word of data that holds an address has a relocation, but in an image that holds at one address (the last section) | an image is position-independent |
| T-3 | A code segment holds instructions alone | every word between a function's first instruction and the next function's decodes |
| T-4 | No value in register `x18` is relied on after a call | the instructions |
| T-5 | A jump to an address goes to a place of its function that can be told (a switch's table entry, an address it holds on every way, a place marked, made or pointed at), or leaves the function | the ways through the function |
| T-6 | Nothing asks the system but by an import | there is no `svc` but one that the front end has written a function for (the last section) |
| T-7 | A function keeps the processor's calling convention, or can be put in where it is called, or can be handed its registers | the instructions, over the direct calls and branches |

T-4 is so because systems take `x18` for themselves; a translation is free to keep it as a register of the function
that reads or writes it, whose value does not outlive a call. A function that saves every register, as an unwinder's
does, is therefore taken.

T-7 takes a compiler's outliner into account, and assembly written by hand. A function that an outliner makes keeps no
convention, and is one straight run of instructions, which okbc puts in at each call. Another that keeps none is
handed every register it touches through the memory below the stack pointer ([design.md](../design.md)). Neither can
be done for one that saves an activation, has a landing pad, or moves the stack pointer by more on one way than on
another; nor, in a program that makes copies of itself, for one that goes on through a register, or to a function that
is not handed its registers and beneath which a copy may begin. The rule is refused at the place, which traps, and the
rest is translated.

Taken to hold, and not looked at: a function called through an address keeps the convention, and so does an import;
a function with a branch of its own leaves nothing for its caller in a register a call does not give back. Such a
function is refused only for what it reads before its first branch and for a register it changes without saving it;
where more is found on some way through it, which may be a way that is never taken, it is taken to keep the
convention, and counted.

The instructions that are read are not in the memory of the translation: a program that reads its own instructions as
data finds zeros there.

An image is refused as well where it asks for more than a translation holds: more than 2 GiB loaded, 512 MiB that is
not in its file, 64 MiB between its segments, or 64 loadable segments. An image is somebody else's bytes: whatever
they say of sizes and counts, what is read of them lies within them.

T-1 to T-4 are for the image format to promise; until it does, okbc looks for itself. A library of Linux that keeps
them is taken as well, for a test.

## What stands for the system

A program of a system has things of it by its own instructions that an image does not have: the thread pointer and the
storage of its threads, and system calls. The front end writes functions in their place, and a note that says where
they are. A loader knows nothing of the note and passes it over: the image runs by itself. Its owner is `okbc`, its
type 1, and it holds eleven numbers of 64 bits, addresses or 0 but for `pointer`:

| | |
|---|---|
| find | a function that gives the calling thread's area: what it has of the image's thread-local variables |
| leave | a function that is called with the area as the thread ends |
| own | the function of the descriptors of the image's own variables: the second word is the offset in the area |
| named | the function of the descriptors of other variables: the second word is the address of two, a function that gives the variable's address and what is added to that |
| call | a function that makes a system call: its arguments in x0 to x5, its number in x8 |
| apart | from here to `end`, the end of a segment of code, lies what only a processor goes through |
| places | from here to `end`, five instructions for each that was replaced |
| end | |
| pointer | 1 where the thread pointer that the image reads is the beginning of the area |
| told | a word that holds the address of a function of the C library (`getppid`) at whose call handlers of signals run: a translation calls it where the program is asked for something as it computes ([module.md](module.md), M-29) |
| base | the address the image holds at, a multiple of 65536, or 0 where it holds at any |

An instruction that was replaced is a branch to its five. The third of them is `mov xN, x0` where the thread pointer was
read into `xN`, and `nop` where a system call was made; where the pointer was set from `xN`, the second is `mov x0, xN`
and the third a call. The fifth is a branch to what follows the instruction. A translation reads `mrs xN, tpidr_el0`,
`svc #0` or `msr tpidr_el0, xN` in its place, and nothing between `apart` and `end`. An image whose note says what is
not so is refused.

An image that holds at one address was linked to lie there. Its addresses are counted from 0, as those of every image,
and a translation has it at `base`: `okbc.base` is that number ([module.md](module.md), M-2). No relocation says which
of its words are addresses. A word that reads as one is taken for one, which changes nothing, the image being where
they are right; what is learned is where functions begin and where a switch goes. No library holds so.
