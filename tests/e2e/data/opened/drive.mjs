// Runs a program that opens a library, as a runner does (docs/spec/module.md): one engine thread
// for a program, another instance for each copy of it, made in the memory the caller left, which is
// put back when the copy has ended.
//
//   node drive.mjs PROGRAM LIBRARY [ROOM]     ROOM: the bytes of engine stack an instance is given
import { readFileSync } from "node:fs";

const [, , programFile, libraryFile, given] = process.argv;
const words = new TextDecoder();
const section = (module, name) => WebAssembly.Module.customSections(module, name)[0];
const read = (file) => {
    const module = new WebAssembly.Module(readFileSync(file));
    const names = section(module, "okbc.names");
    return { module, said: JSON.parse(words.decode(section(module, "okbc"))), ...(names && JSON.parse(words.decode(names))) };
};
const program = read(programFile), library = read(libraryFile);
const kUnit = 65536, kPart = 262144, kImages = 32768;
const pages = Math.ceil(program.said.end / kUnit) + 1024;
const memory = new WebAssembly.Memory({ initial: pages, maximum: 8192, shared: true });
const view = () => new DataView(memory.buffer);
const ended = Symbol("ended");
let handed = 0, crossed = 0;

// The images that came, by their numbers; the program's is 0. Where each lies is in the memory.
const came = [program];
let at = 0;

class Task {
    constructor(isCopy) {
        this.room = new WebAssembly.Global({ value: "i32", mutable: true }, given ? Number(given) : 0x7fffffff);
        this.kal = this.names();
        const okbc = this.okbc = { memory, room: this.room, started: Number(isCopy), deeper: this.deeper(), reach: (number) => this.reach(number) };
        this.exports = new WebAssembly.Instance(program.module, { okbc, kal: this.kal }).exports;
        this.go = given ? WebAssembly.promising(this.exports["okbc.continue"]) : undefined;
        for (const shared of ["images", "leave", "copy"]) okbc[shared] = this.exports["okbc." + shared];
    }
    // The image numbered so, for the calls of this thread.
    reach(number, started = 1) {
        ++crossed;
        const { exports } = new WebAssembly.Instance(came[number].module, { okbc: { ...this.okbc, started, at: BigInt(at) }, kal: this.kal });
        const images = this.okbc.images;
        if (images.length <= number) images.grow(number + 1 - images.length);
        images.set(number, exports["okbc.arrive"]);
    }
    enter(address, first = 0n, second = 0n, stack, thread = 0n) {
        return this.exports["okbc.enter"](address, first, second, stack, thread);
    }
    deeper() {
        if (!given) return () => { throw new Error("no room"); };
        return new WebAssembly.Suspending(async (block) => {
            const left = this.room.value;
            this.room.value = Number(given);
            ++handed;
            await undefined; // the stack that asked is set aside first, so that this one does not pile up on it
            await this.go(block);
            this.room.value = left;
        });
    }
    // The functions between two words of the dynamic section, each called on the caller's stack.
    each(array, size, stack, backwards) {
        const all = view(), base = at + library.said.base, pointers = [];
        let [dynamic] = [0];
        for (let k = 0; k < all.getUint16(base + 56, true); ++k) {
            const header = base + Number(all.getBigUint64(base + 32, true)) + k * all.getUint16(base + 54, true);
            if (all.getUint32(header, true) === 2) dynamic = base + Number(all.getBigUint64(header + 16, true));
        }
        const tags = new Map();
        for (let k = dynamic; all.getBigUint64(k, true); k += 16) tags.set(Number(all.getBigUint64(k, true)), Number(all.getBigUint64(k + 8, true)));
        for (let k = 0; k < (tags.get(size) ?? 0); k += 8) pointers.push(all.getBigUint64(base + tags.get(array) + k, true));
        for (const each of backwards ? pointers.reverse() : pointers) this.enter(each, 0n, 0n, (stack - 256n) & ~15n);
    }
    names() {
        const text = (from) => {
            const bytes = new Uint8Array(memory.buffer, Number(from));
            return words.decode(bytes.slice(0, bytes.indexOf(0)));
        };
        return {
            kal_stdout: () => 1n,
            kal_stream_write: (handle, from, length) => {
                process.stdout.write(new Uint8Array(memory.buffer, Number(from), Number(length)).slice());
                return length;
            },
            kal_exit: () => { throw ended; },
            kal_space_start: (entry, argument, stack) => {
                const left = new Uint8Array(memory.buffer).slice(), child = new Task(true);
                try { child.enter(entry, argument, 0n, stack, this.exports["okbc.thread"].value); } catch (error) { if (error !== ended) throw error; }
                new Uint8Array(memory.buffer).set(left);
                return 0n;
            },
            oki_open: (name, flags, out, why, size, r5, r6, r7, stack) => {
                // At a multiple of 256 KiB behind what there is.
                at = Math.ceil(memory.buffer.byteLength / kPart) * kPart;
                memory.grow(Math.ceil((at + library.said.end) / kUnit) - memory.buffer.byteLength / kUnit);
                const number = came.push(library) - 1;
                this.reach(number, 0);
                const all = view(), add = (word, by) => all.setBigUint64(at + word, all.getBigUint64(at + word, true) + BigInt(by), true);
                const moved = new DataView(section(library.module, "okbc.moved"));
                for (let k = 0; k < moved.byteLength; k += 4) add(moved.getUint32(k, true), at);
                for (const { name, weak, own, at: holds } of library.said.bound) {
                    const is = name in program.names && !(own !== undefined && program.weak.includes(name)) ? program.names[name] : own !== undefined ? at + own : 0;
                    if (!is && !weak) throw new Error("no image has " + name);
                    for (const word of holds) add(word, is);
                }
                for (let part = at / kPart; part * kPart < at + library.said.end; ++part) all.setUint16(kImages + 2 * part, number, true);
                all.setBigUint64(Number(out), BigInt(at), true);
                this.each(25, 27, stack, false);
                return 0n;
            },
            oki_symbol: (image, name) => BigInt(at + library.names[text(name)]),
            oki_close: (image, r1, r2, r3, r4, r5, r6, r7, stack) => (this.each(26, 28, stack, true), 0n),
        };
    }
}

const main = new Task(false);
const enter = given ? WebAssembly.promising(main.exports["okbc.enter"]) : main.exports["okbc.enter"];
try { await enter(main.exports["okbc.entry"].value, 0n, 0n, BigInt(pages * kUnit - 16), 0n); } catch (error) { if (error !== ended) throw error; }
process.stderr.write(`handed on ${handed}, came to a thread ${crossed}\n`);
