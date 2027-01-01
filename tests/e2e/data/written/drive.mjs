// Runs a program that writes code as it runs, as a runner does (docs/spec/module.md): what it
// publishes is translated where it is first gone to. Who translates waits beside: a question is a
// file in the directory ASK, `N.code` and behind it `N.ask`, and the answer another, `N.wasm`.
//
//   node drive.mjs PROGRAM NONE ASK [ROOM]     NONE: the module of no code; ROOM: as in opened/
import { existsSync, readFileSync, renameSync, writeFileSync } from "node:fs";

const [, , programFile, noneFile, ask, given] = process.argv;
const words = new TextDecoder();
const said = (module) => JSON.parse(words.decode(WebAssembly.Module.customSections(module, "okbc")[0]));
const program = new WebAssembly.Module(readFileSync(programFile)), none = new WebAssembly.Module(readFileSync(noneFile));
const kUnit = 65536, kPart = 262144, kImages = 32768;
const end = said(program).end, pages = Math.ceil(end / kUnit) + 2048;
const memory = new WebAssembly.Memory({ initial: pages, maximum: 8192, shared: true });
const view = () => new DataView(memory.buffer);
const ended = Symbol("ended");
let asked = 0, handed = 0, numbers = 0;

// What the program has of openkal.exec: each region in parts of its own, under a number of its own.
const regions = new Map();
const free = [];
let next = Math.ceil(end / kPart) * kPart;
// The modules made of the code of a region: of each, the addresses it has.
function translated(region, address) {
    const found = region.modules.find((each) => each.has.includes(address));
    if (found) return found;
    const name = `${ask}/${++asked}`;
    writeFileSync(`${name}.code`, new Uint8Array(memory.buffer, region.at, region.size).slice());
    writeFileSync(`${name}.part`, `${region.at} ${address}`), renameSync(`${name}.part`, `${name}.ask`);
    const clock = new Int32Array(new SharedArrayBuffer(4));
    while (!existsSync(`${name}.wasm`)) Atomics.wait(clock, 0, 0, 1);
    const module = new WebAssembly.Module(readFileSync(`${name}.wasm`)), made = { module, has: said(module).written };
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
                const at = Number(address), number = view().getUint16(kImages + 2 * Math.floor(at / kPart), true);
                const region = regions.get(number);
                if (!region?.published) throw new Error("nothing was published at " + at);
                this.put(number, translated(region, at).module);
            } });
        this.exports = new WebAssembly.Instance(program, { okbc, kal: this.kal }).exports;
        this.go = given ? WebAssembly.promising(this.exports["okbc.continue"]) : undefined;
        for (const shared of ["images", "leave", "copy"]) okbc[shared] = this.exports["okbc." + shared];
    }
    // A module of the region numbered so, for the calls of this thread.
    put(number, module) {
        if (!this.came.has(module)) this.came.set(module, new WebAssembly.Instance(module, { okbc: { ...this.okbc, started: 1 }, kal: this.kal }).exports["okbc.arrive"]);
        const images = this.okbc.images;
        if (images.length <= number) images.grow(number + 1 - images.length);
        images.set(number, this.came.get(module));
    }
    deeper() {
        if (!given) return () => { throw new Error("no room"); };
        return new WebAssembly.Suspending(async (block) => {
            const left = this.room.value;
            this.room.value = Number(given);
            ++handed;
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
                // Published again it is other code, and what was made of it is nobody's: it has another number (M-33).
                const word = kImages + (2 * Number(at)) / kPart, number = view().getUint16(word, true), region = regions.get(number);
                if (region.published) {
                    regions.delete(number), regions.set(++numbers, { ...region, modules: [] });
                    view().setUint16(word, numbers, true);
                }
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
