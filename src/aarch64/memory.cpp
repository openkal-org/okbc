// Loads and stores: every addressing mode, pairs, the ordered and exclusive ones, the atomic ones,
// and the vector structures.
module okbc.aarch64;

import std;
import okbc.ir;
import :lifter;

namespace okbc::aarch64 {

Value Lifter::load(Value address, std::int64_t offset, int bytes, Type type, bool by_sign) {
    const bool signed_load = by_sign && bytes * 8 < ir::width_of(type);
    return build_.make(signed_load ? Op::load_s : Op::load, type, {address}, offset,
                       static_cast<std::uint8_t>(bytes));
}

void Lifter::store(Value address, std::int64_t offset, int bytes, Value value) {
    build_.store(build_.type_of(value), address, value, offset, static_cast<std::uint8_t>(bytes));
}

namespace {

// What a load or store of one register is, from the size and opc fields.
struct Access {
    int bytes{0};
    bool vector{false}, loads{false}, by_sign{false},
        wide{false};  // wide: the register written is of 64 bits
    bool prefetch{false}, valid{true};
};
Access access_of(std::uint32_t word) {
    const unsigned size = field(word, 31, 30), opc = field(word, 23, 22);
    Access out;
    out.vector = bit(word, 26);
    if (out.vector) {
        out.loads = opc & 1;
        if (opc & 2) {
            out.bytes = 16, out.valid = size == 0;
        } else {
            out.bytes = 1 << size;
        }
        return out;
    }
    out.bytes = 1 << size;
    switch (opc) {
        case 0:
            out.wide = size == 3;
            break;
        case 1:
            out.loads = true, out.wide = size == 3;
            break;
        case 2:
            if (size == 3)
                out.prefetch = true;
            else
                out.loads = out.by_sign = out.wide = true;
            break;
        default:
            out.loads = out.by_sign = true, out.valid = size < 2;
            break;
    }
    return out;
}

}  // namespace

bool Lifter::load_store(std::uint32_t word) {
    if ((word & 0x3f000000) == 0x08000000)
        return exclusive(word);
    if ((word & 0x3f200c00) == 0x19000000) {  // LDAPUR, STLUR: ordered, unscaled
        const auto size = field(word, 31, 30), opc = field(word, 23, 22);
        const int bytes = 1 << size;
        const auto rt = field(word, 4, 0);
        const auto address =
            add(x_or_sp(field(word, 9, 5)), i64(sign_extend(field(word, 20, 12), 9)));
        if (opc == 0) {
            const auto value = bytes == 8 ? x(rt) : w(rt);
            build_.act(Op::atomic_store, build_.type_of(value), {address, value}, 0,
                       static_cast<std::uint8_t>(bytes));
            return true;
        }
        if ((size == 3 && opc != 1) || (size == 2 && opc == 3))
            return fail("no such instruction");
        const bool by_sign = opc >= 2, wide_result = opc == 2 || size == 3;
        const auto type = bytes == 8 ? Type::i64 : Type::i32;
        auto value =
            build_.make(Op::atomic_load, type, {address}, 0, static_cast<std::uint8_t>(bytes));
        if (by_sign)
            value = extend(value, true, bytes * 8, width(wide_result));
        set(rt, value);
        return true;
    }
    if ((word & 0x3b000000) == 0x18000000)
        return load_literal(word);
    if ((word & 0x3a000000) == 0x28000000)
        return load_store_pair(word);
    if ((word & 0x3a000000) == 0x38000000)
        return load_store_register(word);
    if ((word & 0xbe000000) == 0x0c000000)
        return vector_structures(word);
    return fail("a load or store that is not read");
}

bool Lifter::load_store_register(std::uint32_t word) {
    const auto rt = field(word, 4, 0), rn = field(word, 9, 5);
    const bool unsigned_offset = bit(word, 24);
    if (!unsigned_offset && bit(word, 21) && field(word, 11, 10) != 2)
        return atomic(word);
    const auto access = access_of(word);
    if (!access.valid)
        return fail("no such instruction");
    std::int64_t offset = 0;
    bool writeback = false, after = false;
    Value base = x_or_sp(rn), address = base;
    if (unsigned_offset) {
        offset = static_cast<std::int64_t>(field(word, 21, 10)) * access.bytes;
    } else if (bit(word, 21)) {  // register offset
        const auto option = field(word, 15, 13), rm = field(word, 20, 16);
        if ((option & 2) == 0)
            return fail("no such instruction");
        const unsigned scale =
            bit(word, 12)
                ? static_cast<unsigned>(std::countr_zero(static_cast<unsigned>(access.bytes)))
                : 0;
        Value index = option & 1 ? x(rm) : extend(w(rm), option & 4, 32, Type::i64);
        address = add(base, shift_by(Op::shl, index, scale));
    } else {
        const auto mode = field(word, 11, 10);
        offset = sign_extend(field(word, 20, 12), 9);
        if (mode == 1)
            writeback = after = true;
        else if (mode == 3)
            writeback = true;
        else if (mode == 2 && access.vector)
            return fail("no such instruction");
    }
    if (access.prefetch) {
        if (writeback)
            return fail("no such instruction");
        return true;
    }
    if (writeback && !access.vector && rn != 31 && rn == rt)
        return fail("a load or store that moves the register it loads or stores: not defined");
    if (writeback && !after)
        address = add(base, i64(offset)), offset = 0;
    const std::int64_t at = after ? 0 : offset;
    if (access.loads) {
        if (access.vector)
            set_v(rt, load(address, at, access.bytes, Type::v128, false));
        else
            set(rt, load(address, at, access.bytes, width(access.wide), access.by_sign));
    } else if (access.vector) {
        store(address, at, access.bytes, v(rt));
    } else {
        store(address, at, access.bytes, access.bytes == 8 ? x(rt) : w(rt));
    }
    if (writeback)
        set_or_sp(rn, after ? add(base, i64(offset)) : address);
    return true;
}

bool Lifter::load_store_pair(std::uint32_t word) {
    const auto opc = field(word, 31, 30), mode = field(word, 24, 23), rt = field(word, 4, 0),
               rn = field(word, 9, 5), rt2 = field(word, 14, 10);
    const bool vector = bit(word, 26), loads = bit(word, 22);
    int bytes = 0;
    bool by_sign = false;
    if (vector) {
        if (opc == 3)
            return fail("no such instruction");
        bytes = 4 << opc;
    } else {
        if (opc == 3 || (opc == 1 && !loads))
            return fail("a tagged store or no such instruction");
        if (opc == 1 && mode == 0)
            return fail("no such instruction");
        bytes = opc == 2 ? 8 : 4;
        by_sign = opc == 1;
    }
    if (loads && rt == rt2)
        return fail("a pair loaded into one register: not defined");
    const std::int64_t offset = sign_extend(field(word, 21, 15), 7) * bytes;
    const bool writeback = mode == 1 || mode == 3, after = mode == 1;
    if (writeback && !vector && rn != 31 && (rn == rt || rn == rt2))
        return fail("a load or store that moves the register it loads or stores: not defined");
    Value base = x_or_sp(rn), address = base;
    std::int64_t at = offset;
    if (after)
        at = 0;
    else if (writeback)
        address = add(base, i64(offset)), at = 0;
    if (loads) {
        if (vector) {
            const auto first = load(address, at, bytes, Type::v128, false),
                       second = load(address, at + bytes, bytes, Type::v128, false);
            set_v(rt, first), set_v(rt2, second);
        } else {
            const auto type = width(bytes == 8 || by_sign);
            const auto first = load(address, at, bytes, type, by_sign),
                       second = load(address, at + bytes, bytes, type, by_sign);
            set(rt, first), set(rt2, second);
        }
    } else if (vector) {
        store(address, at, bytes, v(rt));
        store(address, at + bytes, bytes, v(rt2));
    } else {
        store(address, at, bytes, bytes == 8 ? x(rt) : w(rt));
        store(address, at + bytes, bytes, bytes == 8 ? x(rt2) : w(rt2));
    }
    if (writeback)
        set_or_sp(rn, after ? add(base, i64(offset)) : address);
    return true;
}

bool Lifter::load_literal(std::uint32_t word) {
    const auto opc = field(word, 31, 30), rt = field(word, 4, 0);
    const bool vector = bit(word, 26);
    const auto address = i64(static_cast<std::int64_t>(
        context_.base + real_of(now_) +
        static_cast<std::uint64_t>(sign_extend(field(word, 23, 5), 19) * 4)));
    if (vector) {
        if (opc == 3)
            return fail("no such instruction");
        set_v(rt, load(address, 0, 4 << opc, Type::v128, false));
        return true;
    }
    switch (opc) {
        case 0:
            set(rt, load(address, 0, 4, Type::i32, false));
            break;
        case 1:
            set(rt, load(address, 0, 8, Type::i64, false));
            break;
        case 2:
            set(rt, load(address, 0, 4, Type::i64, true));
            break;
        default:
            break;  // a prefetch
    }
    return true;
}

bool Lifter::exclusive(std::uint32_t word) {
    const auto size = field(word, 31, 30), rt = field(word, 4, 0), rn = field(word, 9, 5),
               rt2 = field(word, 14, 10), rs = field(word, 20, 16);
    const bool o2 = bit(word, 23), loads = bit(word, 22), o1 = bit(word, 21);
    int bytes = 1 << size;
    const auto address = x_or_sp(rn);
    const auto type_of_bytes = [](int count) { return count == 8 ? Type::i64 : Type::i32; };
    const auto whole = [&](unsigned r, int count) { return count == 8 ? x(r) : w(r); };
    const auto atomic_load = [&](int count) {
        return build_.make(Op::atomic_load, type_of_bytes(count), {address}, 0,
                           static_cast<std::uint8_t>(count));
    };
    if (o2 && !o1) {  // LDAR, STLR, LDLAR, STLLR
        if (rt2 != 31)
            return fail("no such instruction");
        if (loads) {
            set(rt, atomic_load(bytes));
        } else {
            const auto value = whole(rt, bytes);
            build_.act(Op::atomic_store, build_.type_of(value), {address, value}, 0,
                       static_cast<std::uint8_t>(bytes));
        }
        return true;
    }
    if (o2 && o1) {  // CAS
        if (rt2 != 31)
            return fail("no such instruction");
        const auto expected = whole(rs, bytes), made = whole(rt, bytes);
        set(rs, build_.make(Op::atomic_cas, build_.type_of(made), {address, expected, made}, 0,
                            static_cast<std::uint8_t>(bytes)));
        return true;
    }
    bool pair = false;
    if (o1) {
        if (size == 1) {  // CASP of doublewords
            if (rt2 != 31 || (rs & 1) || (rt & 1))
                return fail("no such instruction");
            const auto [low, high] =
                change_pair(address, x(rs), x(rs + 1), x(rt), x(rt + 1), i32(1));
            set(rs, low), set(rs + 1, high);
            return true;
        }
        if (size < 2) {  // CASP: a pair of 32 bits is one of 64
            if (rt2 != 31 || (rs & 1) || (rt & 1))
                return fail("no such instruction");
            const auto both = [&](unsigned first) {
                return two(Op::bit_or, zero_extend(w(first)),
                           shift_by(Op::shl, zero_extend(w(first + 1)), 32));
            };
            const auto old =
                build_.make(Op::atomic_cas, Type::i64, {address, both(rs), both(rt)}, 0, 8);
            set(rs, trunc(old));
            set(rs + 1, trunc(shift_by(Op::shr_u, old, 32)));
            return true;
        }
        if (size == 3) {  // LDXP, STXP of doublewords: the monitor holds both
            const auto second = two(Op::add, address, i64(8));
            const auto load = [&](Value at) {
                return build_.make(Op::atomic_load, Type::i64, {at}, 0, 8);
            };
            if (loads) {
                if (rt == rt2)
                    return fail("a pair loaded into one register: not defined");
                const auto low = load(address), high = load(second);
                build_.act(Op::slot_set, Type::i64, {address}, kMonitorAddressSlot);
                build_.act(Op::slot_set, Type::i64, {low}, kMonitorValueSlot);
                build_.act(Op::slot_set, Type::i64, {high}, kMonitorHighSlot);
                set(rt, low), set(rt2, high);
                return true;
            }
            const auto held =
                compare(Op::eq, build_.make(Op::slot_get, Type::i64, {}, kMonitorAddressSlot),
                        address);
            const auto low = build_.make(Op::slot_get, Type::i64, {}, kMonitorValueSlot),
                       high = build_.make(Op::slot_get, Type::i64, {}, kMonitorHighSlot);
            build_.act(Op::slot_set, Type::i64, {i64(-1)}, kMonitorAddressSlot);
            const auto [was_low, was_high] = change_pair(address, low, high, x(rt), x(rt2), held);
            const auto same =
                two(Op::bit_and, compare(Op::eq, was_low, low), compare(Op::eq, was_high, high));
            set(rs, invert(two(Op::bit_and, held, same)));
            return true;
        }
        pair = true;
        bytes = 8;
    }
    if (loads) {
        const auto value = atomic_load(bytes);
        build_.act(Op::slot_set, Type::i64, {address}, kMonitorAddressSlot);
        build_.act(Op::slot_set, Type::i64, {zero_extend(value)}, kMonitorValueSlot);
        if (pair) {
            if (rt == rt2)
                return fail("a pair loaded into one register: not defined");
            set(rt, trunc(value));
            set(rt2, trunc(shift_by(Op::shr_u, value, 32)));
        } else {
            set(rt, value);
        }
        return true;
    }
    // STXR: stores where the monitor still holds this address and the value there is the one that
    // was loaded.
    const Value value =
        pair ? two(Op::bit_or, zero_extend(w(rt)), shift_by(Op::shl, zero_extend(w(rt2)), 32))
             : whole(rt, bytes);
    const auto watched = build_.make(Op::slot_get, Type::i64, {}, kMonitorAddressSlot);
    const auto held = compare(Op::eq, watched, address);
    const auto expected64 = build_.make(Op::slot_get, Type::i64, {}, kMonitorValueSlot);
    build_.act(Op::slot_set, Type::i64, {i64(-1)}, kMonitorAddressSlot);
    const auto tried = build_.block(), done = build_.block({Type::i32});
    const std::array<Value, 1> failed{i32(1)};
    build_.branch(held, tried, {}, done, failed);
    build_.open(tried);
    const auto expected = bytes == 8 ? expected64 : trunc(expected64);
    const auto old = build_.make(Op::atomic_cas, build_.type_of(value), {address, expected, value},
                                 0, static_cast<std::uint8_t>(bytes));
    const std::array<Value, 1> status{compare(Op::ne, old, expected)};
    build_.jump(done, status);
    build_.open(done);
    set(rs, build_.parameter(done, 0));
    return true;
}

std::pair<Value, Value> Lifter::change_pair(Value address, Value expected_low, Value expected_high,
                                            Value low, Value high, Value on) {
    const auto lock = i64(static_cast<std::int64_t>(context_.lock));
    const auto taking = build_.block(), holding = build_.block(), storing = build_.block(),
               after = build_.block();
    const auto out = build_.block({Type::i64, Type::i64});
    const auto second = two(Op::add, address, i64(8));
    const std::array<Value, 2> nothing{i64(0), i64(0)};
    build_.branch(on, taking, {}, out, nothing);
    build_.open(taking);
    const auto old = build_.make(Op::atomic_cas, Type::i32, {lock, i32(0), i32(1)}, 0, 4);
    build_.branch(compare(Op::eq, old, i32(0)), holding, taking);
    build_.open(holding);
    const auto was_low = build_.make(Op::atomic_load, Type::i64, {address}, 0, 8),
               was_high = build_.make(Op::atomic_load, Type::i64, {second}, 0, 8);
    build_.branch(two(Op::bit_and, compare(Op::eq, was_low, expected_low),
                      compare(Op::eq, was_high, expected_high)),
                  storing, after);
    build_.open(storing);
    build_.act(Op::atomic_store, Type::i64, {address, low}, 0, 8);
    build_.act(Op::atomic_store, Type::i64, {second, high}, 0, 8);
    build_.jump(after);
    build_.open(after);
    build_.act(Op::atomic_store, Type::i32, {lock, i32(0)}, 0, 4);
    const std::array<Value, 2> found{was_low, was_high};
    build_.jump(out, found);
    build_.open(out);
    return {build_.parameter(out, 0), build_.parameter(out, 1)};
}

bool Lifter::atomic(std::uint32_t word) {
    if (bit(word, 26) || field(word, 11, 10) != 0 || bit(word, 24))
        return fail("a pointer-authenticated load or no such instruction");
    const auto size = field(word, 31, 30), rt = field(word, 4, 0), rn = field(word, 9, 5),
               rs = field(word, 20, 16), opc = field(word, 14, 12);
    const bool o3 = bit(word, 15);
    const int bytes = 1 << size;
    const auto type = bytes == 8 ? Type::i64 : Type::i32;
    const auto address = x_or_sp(rn);
    const auto source = bytes == 8 ? x(rs) : w(rs);
    const auto count = static_cast<std::uint8_t>(bytes);
    if (o3) {
        if (opc == 0) {
            set(rt, build_.make(Op::atomic_swap, type, {address, source}, 0, count));
            return true;
        }
        if (opc == 4 && rs == 31) {  // LDAPR
            set(rt, build_.make(Op::atomic_load, type, {address}, 0, count));
            return true;
        }
        return fail("a 64-byte or other instruction that is not read");
    }
    if (opc < 4) {
        constexpr std::array<Op, 4> ops{Op::atomic_add, Op::atomic_and, Op::atomic_xor,
                                        Op::atomic_or};
        const auto operand = opc == 1 ? complement(source) : source;
        set(rt, build_.make(ops[opc], type, {address, operand}, 0, count));
        return true;
    }
    // LDSMAX, LDSMIN, LDUMAX, LDUMIN: a loop that swaps what is larger or smaller in.
    const auto first = build_.make(Op::atomic_load, type, {address}, 0, count);
    const auto loop = build_.block({type}), done = build_.block({type});
    const std::array<Value, 1> started{first};
    build_.jump(loop, started);
    build_.open(loop);
    const auto old = build_.parameter(loop, 0);
    Value mine = source, theirs = old;
    const bool by_sign = opc < 6;
    if (by_sign && bytes < 4)
        mine = extend(source, true, bytes * 8, type), theirs = extend(old, true, bytes * 8, type);
    const bool greatest = (opc & 1) == 0;
    const auto less = build_.make(by_sign ? Op::lt_s : Op::lt_u, Type::i32, {theirs, mine});
    const auto made = greatest ? select(less, source, old) : select(less, old, source);
    const auto seen = build_.make(Op::atomic_cas, type, {address, old, made}, 0, count);
    const std::array<Value, 1> again{seen}, out{old};
    build_.branch(compare(Op::eq, seen, old), done, out, loop, again);
    build_.open(done);
    set(rt, build_.parameter(done, 0));
    return true;
}

bool Lifter::vector_structures(std::uint32_t word) {
    const bool q = bit(word, 30), single = bit(word, 24), post = bit(word, 23),
               loads = bit(word, 22);
    const auto rt = field(word, 4, 0), rn = field(word, 9, 5), rm = field(word, 20, 16),
               size = field(word, 11, 10);
    if (!post && rm != 0 && !(single && bit(word, 21)))
        return fail("no such instruction");
    const auto base = x_or_sp(rn);
    const auto reg_at = [](unsigned first, unsigned i) { return (first + i) % 32; };
    unsigned total = 0;
    if (!single) {
        const auto opcode = field(word, 15, 12);
        unsigned registers = 0, structure = 1;
        switch (opcode) {
            case 7:
                registers = 1;
                break;
            case 10:
                registers = 2;
                break;
            case 6:
                registers = 3;
                break;
            case 2:
                registers = 4;
                break;
            case 8:
                registers = 2, structure = 2;
                break;
            case 4:
                registers = 3, structure = 3;
                break;
            case 0:
                registers = 4, structure = 4;
                break;
            default:
                return fail("no such instruction");
        }
        if (bit(word, 21))
            return fail("no such instruction");
        if (size == 3 && !q && structure != 1)
            return fail("no such instruction");
        const unsigned each = q ? 16 : 8, lane = 1u << size;
        total = each * registers;
        if (structure == 1) {
            for (unsigned i = 0; i < registers; ++i) {
                if (loads)
                    set_v(reg_at(rt, i),
                          load(base, i * each, static_cast<int>(each), Type::v128, false));
                else
                    store(base, i * each, static_cast<int>(each), v(reg_at(rt, i)));
            }
        } else {  // LD2–LD4, ST2–ST4: one lane of each register after another
            const unsigned lanes = each / lane;
            for (unsigned element = 0; element < lanes; ++element) {
                for (unsigned i = 0; i < structure; ++i) {
                    const std::int64_t at = (element * structure + i) * lane;
                    const auto type = lane == 8 ? Type::i64 : Type::i32;
                    if (loads) {
                        const auto value = load(base, at, static_cast<int>(lane), type, false);
                        const auto into = element == 0 ? zero_vector() : v(reg_at(rt, i));
                        set_v(reg_at(rt, i), build_.make(Op::replace, Type::v128, {into, value},
                                                         element, static_cast<std::uint8_t>(lane)));
                    } else {
                        const auto value = build_.make(Op::lane, type, {v(reg_at(rt, i))}, element,
                                                       static_cast<std::uint8_t>(lane));
                        store(base, at, static_cast<int>(lane), value);
                    }
                }
            }
        }
    } else {  // one lane of one register to four, or all lanes of them from one value (LD1R …)
        const auto opcode = field(word, 15, 13);
        const unsigned s = bit(word, 12), structure = ((opcode & 1) << 1 | bit(word, 21)) + 1;
        unsigned scale = opcode >> 1, index = 0;
        bool replicate = false;
        switch (scale) {
            case 3:
                if (!loads || s)
                    return fail("no such instruction");
                scale = size, replicate = true;
                break;
            case 0:
                index = q << 3 | s << 2 | size;
                break;
            case 1:
                if (size & 1)
                    return fail("no such instruction");
                index = q << 2 | s << 1 | size >> 1;
                break;
            default:
                if (size == 0) {
                    index = q << 1 | s;
                } else {
                    if (size != 1 || s)
                        return fail("no such instruction");
                    index = q, scale = 3;
                }
                break;
        }
        const unsigned lane = 1u << scale;
        total = lane * structure;
        const auto type = lane == 8 ? Type::i64 : Type::i32;
        for (unsigned i = 0; i < structure; ++i) {
            const std::int64_t at = i * lane;
            const auto target = reg_at(rt, i);
            if (replicate) {
                const auto one = build_.make(Op::splat, Type::v128,
                                             {load(base, at, static_cast<int>(lane), type, false)},
                                             0, static_cast<std::uint8_t>(lane));
                set_v(target, q ? one : build_.make(Op::vector_and, Type::v128, {one, low_half()}));
            } else if (loads) {
                const auto value = load(base, at, static_cast<int>(lane), type, false);
                set_v(target, build_.make(Op::replace, Type::v128, {v(target), value}, index,
                                          static_cast<std::uint8_t>(lane)));
            } else {
                store(base, at, static_cast<int>(lane),
                      build_.make(Op::lane, type, {v(target)}, index,
                                  static_cast<std::uint8_t>(lane)));
            }
        }
    }
    if (post)
        set_or_sp(rn, add(base, rm == 31 ? i64(total) : x(rm)));
    return true;
}

}  // namespace okbc::aarch64
