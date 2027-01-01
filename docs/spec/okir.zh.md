# okir

okbc 从一处读入、向另一处写出之间的程序形式。它是内部形式：okbc 之外没有别的程序读它，改动不另行通知。写在这里是因为每个后端都要以它为依据。

## 组成

| | |
|---|---|
| 模块 | 函数、导入、数据、经地址调用的签名、这类调用可以去到的地址、宿主按名字调用的函数 |
| 函数 | 名字、它从哪个地址读来、签名、若干块；第一个块的参数就是函数的参数 |
| 块 | 参数、操作、一个结尾 |
| 值 | 只给出一次，由一个操作或作为块的参数；只有一个类型 |
| 类型 | `i32` `i64` `f32` `f64` `v128`；地址是 `i64` |

没有标志。寄存器在解码写入时是变量（`get`、`set`），之后是值；32 位的写入是 `i32`，读 64 位处加宽。比较在用到结果的地方做。任务在内存之外保留的东西是编号的字（`slot.get`、`slot.set`）；字 0 是线程的；从字 15 起，是该线程在各个镜像上的变量的地址，还没有取过时为 0。

常量可以是"无"（`extra` 1）：寄存器从未被写过时所持的东西。任何比特都可以代它：对它的存储被省去，边不写它。

## 规则

1. 每个操作对每个输入都有定义。除以 0 得 0，最小的整数除以 −1 是它自己，移位量按宽度取模。处理器另有做法的，由解码它的一侧写明；目标另有做法的，由写出它的一侧处理。
2. 值在每条到达路径上都先给出、后使用。
3. 边把块所接受的给它。一条边的全部实参在任何参数被写入之前读出。没有边通向第一个块。
4. 越过内存的访问结束程序，并指出是哪条指令。
5. 每个操作带着它读来处的指令地址。

`verify` 检查第 2、3 条、类型与每个下标的范围，并指出每一处不成立的地方。

## 操作

| | |
|---|---|
| `const` | 给定的位；`i32` 取低半部分 |
| `place` `i64 n` | 镜像所放之处再加 *n*：运行时才知道放在哪里的镜像，它的一个地址 |
| `add` `sub` `mul` `div.s` `div.u` `and` `or` `xor` `shl` `shr.s` `shr.u` `rotr` | 同一类型的两个整数 |
| `mul_high.s` `mul_high.u` | 乘积的高半部分 |
| `clz` `ctz` `byte_swap` `bit_reverse` `popcount` | 一个整数；0 的 `clz` 与 `ctz` 是宽度 |
| `extend.s` `extend.u` T `%v, n` | 低 *n* 位扩展到 T |
| `trunc` `i32 %v` | `i64` 的低半部分 |
| `bits.s` `bits.u` T `%v, at, n` | 从第 *at* 位起的 *n* 位，扩展 |
| `insert` T `%v, %part, at, n` | `%v`，其中从 *at* 起的 *n* 位取自 `%part` 的最低位 |
| `eq` `ne` `lt.s` `lt.u` `le.s` `le.u` | 0 或 1 |
| `carry.add` `overflow.add` `overflow.sub` | 和是否进位、带符号结果是否放不下 |
| `select` T `%c, %a, %b` | `%c` 非 0 时是 `%a` |
| `load` `load.s` T *n* `%a + k` | `%a` + *k* 处的 *n* 字节，低位在前，零扩展或符号扩展 |
| `store` T *n* `%a + k, %v` | `%v` 的低 *n* 字节 |
| `atomic.load` `atomic.store` | 同上，对每个任务同时完成、全部按一个次序 |
| `atomic.add` `atomic.and` `atomic.or` `atomic.xor` `atomic.swap` | 同时完成；给出原值 |
| `atomic.cas` T *n* `(%a, %expected, %new)` | 原值是 `%expected` 时存 `%new`；给出原值 |
| `fence` | 之前的与之后的排序 |
| `memory.copy` `(%to, %from, %n)` | 如同经过一份自己的副本 |
| `memory.fill` `(%to, %byte, %n)` | |
| `get` `set` | 函数的变量；只在解码与 `values` 之间 |
| `slot.get` `slot.set` | 任务的一个编号的字 |
| `call` `@f(…)` | 函数或导入 |
| `call.indirect` `s %a(…)` | 地址 `%a` 上签名为 *s* 的函数；不可调用或签名不符时结束程序 |

浮点按 IEEE 754，舍入到最近、平局取偶。

| | |
|---|---|
| `f.add` `f.sub` `f.mul` `f.div` `f.min` `f.max` `f.neg` `f.abs` `f.sqrt` `f.ceil` `f.floor` `f.trunc` `f.nearest` | 某一类型，或向量的每个通道 |
| `f.fma` `%a, %b, %c` | `%a` × `%b` + `%c`，只舍入一次 |
| `f.eq` `f.lt` `f.le` | 0 或 1；通道里全 1 或 0 |
| `convert.s` `convert.u` | 整数转到最近的浮点数 |
| `truncate.s` `truncate.u` | 浮点向零取整，限制在可表示范围；NaN 得 0 |
| `demote` `promote` | `f64` 与 `f32` 之间；向量时，两个双精度到低两个单精度（高位为 0），或低两个单精度到两个双精度 |
| `bitcast` | 同样的位，另一个同宽的类型 |

向量是 16 字节，按 1、2、4 或 8 字节的通道读。

| | |
|---|---|
| `vector` `splat` `lane` `lane.s` `replace` | 常量、每个通道同一整数、取出一个通道、替换一个通道 |
| `shuffle` `pick` | 两个向量的字节按常量名取；一个向量的字节按另一个给出的名取 |
| `vector.and` `vector.or` `vector.xor` `vector.andnot` `vector.not` `bit_select` | 按位 |
| `lanes.add` `lanes.sub` `lanes.mul` `lanes.min.s` `lanes.min.u` `lanes.max.s` `lanes.max.u` `lanes.neg` `lanes.abs` `lanes.popcount` | 逐通道 |
| `lanes.eq` `lanes.lt.s` `lanes.lt.u` `lanes.le.s` `lanes.le.u` | 逐通道；结果的通道全 1 或 0 |
| `lanes.shl` `lanes.shr.s` `lanes.shr.u` | 每个通道按一个 `i32` 移位，按通道宽度取模 |
| `lanes.add_sat.s` `lanes.add_sat.u` `lanes.sub_sat.s` `lanes.sub_sat.u` `lanes.avg.u` | 限制在通道范围；平均向上取整 |
| `lanes.q15` `lanes.dot` | 16 位通道的舍入高位乘积；每对的两个乘积相加到 4 字节通道 |
| `widen_low.s` `widen_low.u` `widen_high.s` `widen_high.u` | 一半通道各自加宽 |
| `narrow` `narrow.s` `narrow.u` | 两个向量的通道限制到一半宽度 |
| `aes.sub` `aes.unsub` | 每个字节经 AES 的 S 盒，或反向 |
| `carryless` | 两个 `i64` 按 GF(2) 上的多项式相乘，128 位 |
| `crc` `(%c, %v)` | 按给定多项式，由 `%c` 对 `%v` 的低位字节做反射 CRC |
| `protect` `leave.to` `resumed` `caught` | 见下 |
| `hold` `held` `unwind` | 见下 |
| `hear` `(%sp)` | 位于循环开头：有人对程序提出请求时，调用其地址存于指令所给位置的函数，栈止于 `%sp`（[module.zh.md](module.zh.md)，M-29） |

块以 `jump`、`branch %c then, else`、`choose %n edge, …`（*n* 不指向任何一条时取最后一条）、`give` 或 `trap` 结尾。

## 离开与返回

一个函数可以列出它能被返回到的地址（`resumes`）。`protect (%sp)` 说明这次活动进入时的栈指针；`leave.to (%address, %sp, %x0, %x1)` 结束活动，直到最内层在 `%address` 处可返回、且栈指针高于 `%sp` 的那一个，并让该函数从第一个块重新开始。`resumed` 说是哪一处，首次进入为 0；`caught` 给出 `%x0` 或 `%x1`。`kept` 里列出的变量跨越时保持值。

函数还可以列出它的若干调用之后的地址，在这些调用之下程序能开出自身的拷贝（`entries`）。`unwind (%record)` 结束运行器那次调用之上的全部活动，每个有 `entries` 的函数在它经过时于最后一条记录之下写一条记录：它在记录的各个位置（指令所带的数）上最后一次交给 `hold` 的值。凭记录重建时，函数用 `held (%record)` 读出它，并在同一次调用之后继续（[module.md](module.md)，M-20）。位置依次是 x19 … x28、x29、sp、v8 … v15 的低半、活动当时所在的是哪一次调用，以及调用 `setjmp` 处保留的值。

## 文本

```
func @half 0x500 (i32) -> (i32) {
b0(%0: i32):
    %1 = const i32 1
    %2 = shr.u i32 %0, %1                        ; 0x504
    give %2
}
```

`print` 写出的，`parse` 读回同一个模块。测试就用它写。

## 运行

`run` 在一个字节数组上一条接一条地做模块所说的事。它慢，但它是依据：后端与 `run` 给出同样结果才算对。它不重新建出活动。
