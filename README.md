# okbc

The openkal binary compiler: it reads a program that is already built and writes the same program for another
target, without its source. An [ok image](https://github.com/openkal-org/openkal-image) is what it reads and what
its parts exchange.

```
a program linked with musl ──▶ .oke ──▶ okir ──▶ WebAssembly
```

It is being built. Nothing is released, and what is described here changes without notice.

| First | Later |
|---|---|
| aarch64 images to WebAssembly (wasm32) | x86-64 images, images as a target |
| programs of Linux linked with musl, made into images | |

An image runs by itself under `okrun`, so each half is checked alone: what a front end writes is run, and what a back
end writes is compared with it. `okir`, the form between, is internal.

## License

Apache-2.0.
