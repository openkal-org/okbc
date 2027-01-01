# okbc

The openkal binary compiler: it reads a program that is already built and writes the same program for another
target, without its source. An [ok image](https://github.com/openkal-org/openkal-image) is what it reads and what
its parts exchange.

```
a program linked with musl ──▶ .oke ──▶ okir ──▶ WebAssembly
```

It is being built. Nothing is released, and what is described here changes without notice.

```
okbc program.oke -o program.wasm                              # an image, as a module
okbc --key program.oke                                        # the name a cache keeps that module under
okbc busybox --to oke --with libokrt.okso -o busybox.oke      # a program of Linux, as an image
okbc busybox.oke --with libokrt.okso -o busybox.wasm          # the image and its C library, as one module
```

| First | Later |
|---|---|
| aarch64 images to WebAssembly (wasm32) | x86-64 images, images as a target |
| programs of Linux linked with musl, with libraries or statically, made into images | |

An image runs by itself under `okrun`, so each half is checked alone: what a front end writes is run, and what a back
end writes is compared with it.

## What is translated

Programs of Alpine Linux for aarch64, made into images with their libraries and translated, run under Node and write
what they write natively: busybox, git, Lua, Python, Perl, jq, SQLite's shell, QuickJS, gawk, mawk, sed, grep, bc, dc,
gzip, bzip2, zstd, file, diff, patch, bison, flex with m4 as its child, make, less, Tcl, tree, MicroPython, OpenSSL
with its assembly, and of those in Rust ripgrep, bat, tokei and the tools of uutils. clangd, and clang 23, are
translated whole. What a program and its libraries have for each thread is each thread's own. A library that a program
opens as it runs (`dlopen`) is an image of its own, translated by itself: 58 extension modules of Python are, and 47
of Perl, and C++ exceptions pass between such a library and its program. Handlers of signals run also while a program
computes: an interruption ends a loop of Python. Programs linked statically with musl are translated too: Alpine's
busybox and apk, and fd, ripgrep, bat, sd, just and uutils as their projects publish them, which lie at one address.

Code that a program writes as it runs is translated where it is gone to, if its memory is openkal's; libokrt does not
give such memory yet, so PCRE2 matches without its JIT and a callback of Python's `ctypes` is refused. A program stops
where its C library has no answer: over libokrt 1.0.5 just, which asks for a handler of SIGQUIT, and fish, which asks
for `eventfd`.

## Documents

- [Design](docs/design.md) ([中文](docs/design.zh.md))
- [okir, the form between](docs/spec/okir.md)
- [Images that can be translated](docs/spec/images.md)
- [The module that is written](docs/spec/module.md)
