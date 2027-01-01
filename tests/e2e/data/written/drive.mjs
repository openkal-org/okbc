// Runs a program that writes code as it runs, as a runner does (docs/spec/module.md): what it
// publishes is translated where it is first gone to. Who translates waits beside: a question is a
// file in the directory ASK, `N.code` and behind it `N.ask`, and the answer another, `N.wasm`.
//
//   node drive.mjs PROGRAM NONE ASK [ROOM]     NONE: the module of no code; ROOM: as in opened/, and some more
import { existsSync, readFileSync, renameSync, writeFileSync } from "node:fs";

const [, , programFile, noneFile, ask, given] = process.argv;
const words = new TextDecoder();
const said = (module) => JSON.parse(words.decode(WebAssembly.Module.customSections(module, "okbc")[0]));
const program = new WebAssembly.Module(readFileSync(programFile)), none = new WebAssembly.Module(readFileSync(noneFile));
const kUnit = 65536, kPart = 262144, kImages = 32768, kChanges = 108;
const end = said(program).end, pages = Math.ceil(end / kUnit) + 2048;
const memory = new WebAssembly.Memory({ initial: pages, maximum: 8192, shared: true });
const view = () => new DataView(memory.buffer);
const ended = Symbol("ended");
let asked = 0, handed = 0, numbers = 0;

// What the program has of openkal.exec: each region in parts of its own, under a number of its own.
const regions = new Map();
const free = [];
let next = Math.ceil(end / kPart) * kPart;
// The modules made of the code of a region: of each, where it is entered and the code it was made of.
const codeOf = (read) => Buffer.concat(Array.from({ length: read.length / 2 }, (_, k) => new Uint8Array(memory.buffer, read[2 * k], read[2 * k + 1] - read[2 * k]).slice()));
function translated(region, address) {
    region.modules = region.modules.filter((each) => !each.has.includes(address) || each.code.equals(codeOf(each.read)));
    const found = region.modules.find((each) => each.has.includes(address));
    if (found) return found;
    const name = `${ask}/${++asked}`;
    writeFileSync(`${name}.code`, new Uint8Array(memory.buffer, region.at, region.size).slice());
    writeFileSync(`${name}.part`, `${region.at} ${address}`), renameSync(`${name}.part`, `${name}.ask`);
    const clock = new Int32Array(new SharedArrayBuffer(4));
    while (!existsSync(`${name}.wasm`)) Atomics.wait(clock, 0, 0, 1);
    const module = new WebAssembly.Module(readFileSync(`${name}.wasm`)), { written: has, read } = said(module), made = { module, has, read, code: codeOf(read) };
    if (!made.has.includes(address)) throw new Error("the module does not have what it was asked for");
    region.modules.push(made);
    return made;
}

class Task {
    constructor(isCopy) {
        this.room = new WebAssembly.Global({ value: "i32", mutable: true }, given ? Number(given) : 0x7fffffff);
        this.kal = this.names(), this.came = new Map();
        const okbc = (this.okbc = { memory, room: this.room, started: Number(isCopy), deeper: this.deeper(), at: 0n,
            reach: (number) => this.put(number, none),
            absent: (address) => {
                const since = Atomics.load(new Int32Array(memory.buffer), kChanges / 4), at = Number(address), number = view().getUint16(kImages + 2 * Math.floor(at / kPart), true);
                const region = regions.get(number);
                if (!region?.published) throw new Error("nothing was published at " + at);
                this.put(number, translated(region, at).module, since);
            } });
        this.exports = new WebAssembly.Instance(program, { okbc, kal: this.kal }).exports;
        this.go = given ? WebAssembly.promising(this.exports["okbc.continue"]) : undefined;
        for (const shared of ["images", "leave", "copy"]) okbc[shared] = this.exports["okbc." + shared];
    }
    // A module of the region numbered so, for the calls of this thread.
    put(number, module, as_of = 0) {
        if (!this.came.has(module)) {
            const since = new WebAssembly.Global({ value: "i32", mutable: true }, 0);
            this.came.set(module, { since, arrive: new WebAssembly.Instance(module, { okbc: { ...this.okbc, started: 1, since }, kal: this.kal }).exports["okbc.arrive"] });
        }
        const { since, arrive } = this.came.get(module);
        since.value = as_of; // it holds as of then
        const images = this.okbc.images;
        if (images.length <= number) images.grow(number + 1 - images.length);
        images.set(number, arrive);
    }
    deeper() {
        if (!given) return () => { throw new Error("no room"); };
        return new WebAssembly.Suspending(async (block) => {
            const left = this.room.value;
            this.room.value = Number(given) + (++handed * 520) % 8192; // so that it ends in every function
            await undefined; // the stack that asked is set aside first
            await this.go(block);
            this.room.value = left;
        });
    }
    names() {
        return {
            kal_stdout: () => 1n,
            kal_stream_write: (handle, from, length) => {
                process.stdout.write(new Uint8Array(memory.buffer, Number(from), Number(length)).slice());
                return length;
            },
            kal_exit: () => { throw ended; },
            kal_space_start: (entry, argument, stack) => {
                const left = new Uint8Array(memory.buffer).slice(), child = new Task(true);
                try { child.exports["okbc.enter"](entry, argument, 0n, stack, this.exports["okbc.thread"].value); } catch (error) { if (error !== ended) throw error; }
                new Uint8Array(memory.buffer).set(left);
                return 0n;
            },
            kal_exec_alloc: (size) => {
                const at = free.pop() ?? next, number = ++numbers;
                next = Math.max(next, at + kPart);
                new Uint8Array(memory.buffer).fill(0, at, at + Number(size));
                regions.set(number, { at, size: Number(size), published: false, modules: [] });
                view().setUint16(kImages + (2 * at) / kPart, number, true);
                return BigInt(at);
            },
            kal_exec_publish: (at) => {
                // Published again it may be other code: what was made of it is looked at again (M-33).
                const region = regions.get(view().getUint16(kImages + (2 * Number(at)) / kPart, true));
                if (region.published) Atomics.add(new Int32Array(memory.buffer), kChanges / 4, 1);
                region.published = true;
                return 0n;
            },
            kal_exec_free: (region) => {
                const word = kImages + (2 * Number(region)) / kPart;
                regions.delete(view().getUint16(word, true)), view().setUint16(word, 0, true), free.push(Number(region));
                return 0n;
            },
        };
    }
}

const main = new Task(false);
const enter = given ? WebAssembly.promising(main.exports["okbc.enter"]) : main.exports["okbc.enter"];
try { await enter(main.exports["okbc.entry"].value, 0n, 0n, BigInt(pages * kUnit - 16), 0n); } catch (error) { if (error !== ended) throw error; }
process.stderr.write(`handed on ${handed}, translated ${asked}\n`);
