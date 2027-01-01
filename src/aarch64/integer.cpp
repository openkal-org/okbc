// Data processing, immediate and register, and the system instructions.
module okbc.aarch64;

import std;
import okbc.ir;
import :lifter;

namespace okbc::aarch64 {

std::optional<std::uint64_t> bit_mask(unsigned n, unsigned immr, unsigned imms, bool wide) {
    if (!wide && n)
        return std::nullopt;
    const unsigned pattern = n << 6 | (~imms & 0x3f);
    const int length = 31 - std::countl_zero(static_cast<std::uint32_t>(pattern));
    if (length < 1)
        return std::nullopt;
    const unsigned size = 1u << length, levels = size - 1;
    const unsigned ones = imms & levels, turn = immr & levels;
    if (ones == levels)
        return std::nullopt;
    std::uint64_t element = ones == 63 ? ~std::uint64_t{0} : (std::uint64_t{1} << (ones + 1)) - 1;
    if (turn)
        element = (element >> turn | element << (size - turn)) &
                  (size == 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << size) - 1);
    std::uint64_t out = 0;
    for (unsigned at = 0; at < 64; at += size)
        out |= element << at;
    return wide ? out : out & 0xffff'ffff;
}

bool moves_sp(std::uint32_t word) {
    const bool to_sp = (word & 0x1f) == 31;
    if ((word & 0x3f800000) == 0x11000000 && to_sp)  // ADD, SUB (immediate)
        return true;
    if ((word & 0x3fe00000) == 0x0b200000 && to_sp)  // ADD, SUB (extended register)
        return true;
    const bool single = (word & 0x3b200400) == 0x38000400, pair = (word & 0x3a800000) == 0x28800000;
    return (single || pair) && ((word >> 5) & 0x1f) == 31;
}

Flow flow_of(std::uint32_t word, std::uint64_t address) {
    const auto relative = [&](std::int64_t offset) {
        return address + static_cast<std::uint64_t>(offset * 4);
    };
    if (word == kCallsNext)
        return {};
    if ((word & 0x7c000000) == 0x14000000)
        return {bit(word, 31) ? Flow::call : Flow::jump,
                relative(sign_extend(word & 0x3ffffff, 26))};
    if ((word & 0xff000000) == 0x54000000) {
        const auto target = relative(sign_extend(field(word, 23, 5), 19));
        return {(word & 0xe) == 0xe ? Flow::jump : Flow::conditional,
                target};  // AL and NV always go
    }
    if ((word & 0x7e000000) == 0x34000000)
        return {Flow::conditional, relative(sign_extend(field(word, 23, 5), 19))};
    if ((word & 0x7e000000) == 0x36000000)
        return {Flow::conditional, relative(sign_extend(field(word, 18, 5), 14))};
    const auto reg = field(word, 9, 5);
    if ((word & 0xfffffc1f) == 0xd61f0000)
        return {Flow::jump_register, 0, reg};
    if ((word & 0xfffffc1f) == 0xd63f0000)
        return {Flow::call_register, 0, reg};
    if ((word & 0xfffffc1f) == 0xd65f0000)
        return {Flow::leave};
    // The forms of pointer authentication: nothing is signed here, so they are the plain ones.
    if (word == 0xd65f0bff || word == 0xd65f0fff)
        return {Flow::leave};
    if ((word & 0xfefff800) == 0xd61f0800)
        return {bit(word, 21) ? Flow::call_register : Flow::jump_register, 0, reg};
    // BRK, HLT, UDF.
    if ((word & 0xffe0001f) == 0xd4200000 || (word & 0xffe0001f) == 0xd4400000 ||
        (word & 0xffff0000) == 0)
        return {Flow::stop};
    return {};
}

std::optional<Flags> flags_left(std::uint32_t word) {
    const bool wide = bit(word, 31);
    // ADDS and SUBS: immediate, shifted and extended register.
    if (((word & 0x1f800000) == 0x11000000 || (word & 0x1f000000) == 0x0b000000) && bit(word, 29))
        return Flags{bit(word, 30) ? Flags::sub : Flags::add, wide};
    // ANDS and BICS.
    if (((word & 0x1f800000) == 0x12000000 || (word & 0x1f000000) == 0x0a000000) &&
        field(word, 30, 29) == 3)
        return Flags{Flags::logic, wide};
    if ((word & 0x1fe0fc00) == 0x1a000000 && bit(word, 29))
        return Flags{Flags::adc, wide};
    if ((word & 0x1fe00000) == 0x1a400000)
        return Flags{bit(word, 30) ? Flags::sub : Flags::add, wide, true,
                     static_cast<std::uint8_t>(word & 0xf)};
    // FCMP, FCMPE and FCCMP of single and double.
    if ((word & 0xffa0fc07) == 0x1e202000)
        return Flags{Flags::floats, bit(word, 22)};
    if ((word & 0xffa00c00) == 0x1e200400)
        return Flags{Flags::floats, bit(word, 22), true, static_cast<std::uint8_t>(word & 0xf)};
    if ((word & 0xffffffe0) == 0xd51b4200)
        return Flags{Flags::packed};
    // CFINV, RMIF, SETF8 and SETF16 change some of the four and keep the others.
    if (word == 0xd500401f || (word & 0xffe07c10) == 0xba000400 ||
        (word & 0xffffbc1f) == 0x3a00080d)
        return Flags{Flags::packed};
    if ((word & 0xfffffc00) == 0x1e7e0000)
        return Flags{Flags::packed};  // FJCVTZS
    return std::nullopt;
}

bool Lifter::holds_of_bits(unsigned cond, unsigned nzcv) {
    const bool n = nzcv >> 3 & 1, z = nzcv >> 2 & 1, c = nzcv >> 1 & 1, v = nzcv & 1;
    bool out = true;
    switch (cond >> 1) {
        case 0:
            out = z;
            break;
        case 1:
            out = c;
            break;
        case 2:
            out = n;
            break;
        case 3:
            out = v;
            break;
        case 4:
            out = c && !z;
            break;
        case 5:
            out = n == v;
            break;
        case 6:
            out = n == v && !z;
            break;
        default:
            return true;
    }
    return cond & 1 ? !out : out;
}

void Lifter::set_flags(Flags flags, Value a, Value b) {
    flags_ = flags;
    if (flags.what == Flags::floats) {
        build_.set(kFloatA, a), build_.set(kFloatB, b);
        return;
    }
    build_.set(kFlagA, a);
    build_.set(kFlagB, b);
}

// What the four bits are, from the operands they are of.
Value Lifter::four_bits(const Flags& flags) {
    if (flags.what == Flags::packed || flags.what == Flags::unknown)
        return build_.get(Type::i32, kNzcv);
    Value out = i32(0);
    // N, Z, C, V: the conditions MI, EQ, CS and VS, at the bits 3 to 0.
    for (const auto [cond, at] : {std::pair{4u, 3}, {0u, 2}, {2u, 1}, {6u, 0}}) {
        const auto one = condition_of(cond, flags);
        out = two(Op::bit_or, out, shift_by(Op::shl, one, static_cast<std::uint32_t>(at)));
    }
    return out;
}

Value Lifter::condition_of(unsigned cond, const Flags& flags) {
    if ((cond >> 1) == 7)
        return i32(1);
    if (flags.conditional) {
        Flags plain = flags;
        plain.conditional = false;
        const auto held = build_.get(Type::i32, kFlagC);
        return select(held, condition_of(cond, plain), i32(holds_of_bits(cond, flags.otherwise)));
    }
    const bool negated = cond & 1;
    const auto kind = cond >> 1;
    const auto yes = [&](Value value) { return negated ? invert(value) : value; };
    if (flags.what == Flags::packed || flags.what == Flags::unknown) {
        const auto bits = build_.get(Type::i32, kNzcv);
        const auto one = [&](int at) { return build_.make(Op::bits_u, Type::i32, {bits}, at, 1); };
        switch (kind) {
            case 0:
                return yes(one(2));
            case 1:
                return yes(one(1));
            case 2:
                return yes(one(3));
            case 3:
                return yes(one(0));
            case 4:
                return yes(two(Op::bit_and, one(1), invert(one(2))));
            case 5:
                return yes(compare(Op::eq, one(3), one(0)));
            default:
                return yes(two(Op::bit_and, compare(Op::eq, one(3), one(0)), invert(one(2))));
        }
    }
    if (flags.what == Flags::floats) {
        const auto a = build_.get(Type::f64, kFloatA), b = build_.get(Type::f64, kFloatB);
        const auto less = [&](Value one, Value other) { return compare(Op::f_lt, one, other); };
        const auto equal = [&](Value one, Value other) { return compare(Op::f_eq, one, other); };
        const auto ordered = [&] { return two(Op::bit_and, equal(a, a), equal(b, b)); };
        // Unordered is 0011, equal 0110, less 1000, greater 0010.
        switch (cond) {
            case 0:
                return equal(a, b);
            case 1:
                return invert(equal(a, b));
            case 2:
                return invert(less(a, b));
            case 3:
                return less(a, b);
            case 4:
                return less(a, b);
            case 5:
                return invert(less(a, b));
            case 6:
                return invert(ordered());
            case 7:
                return ordered();
            case 8:
                return invert(compare(Op::f_le, a, b));
            case 9:
                return compare(Op::f_le, a, b);
            case 10:
                return compare(Op::f_le, b, a);
            case 11:
                return invert(compare(Op::f_le, b, a));
            case 12:
                return less(b, a);
            default:
                return invert(less(b, a));
        }
    }
    const auto a = build_.get(width(flags.wide), kFlagA), b = build_.get(width(flags.wide), kFlagB);
    const auto zero = [&] { return wide_constant(flags.wide, 0); };
    if (flags.what == Flags::sub) {
        switch (cond) {
            case 0:
                return compare(Op::eq, a, b);
            case 1:
                return compare(Op::ne, a, b);
            case 2:
                return compare(Op::le_u, b, a);
            case 3:
                return compare(Op::lt_u, a, b);
            case 4:
                return compare(Op::lt_s, two(Op::sub, a, b), zero());
            case 5:
                return compare(Op::le_s, zero(), two(Op::sub, a, b));
            case 6:
                return compare(Op::overflow_sub, a, b);
            case 7:
                return invert(compare(Op::overflow_sub, a, b));
            case 8:
                return compare(Op::lt_u, b, a);
            case 9:
                return compare(Op::le_u, a, b);
            case 10:
                return compare(Op::le_s, b, a);
            case 11:
                return compare(Op::lt_s, a, b);
            case 12:
                return compare(Op::lt_s, b, a);
            default:
                return compare(Op::le_s, a, b);
        }
    }
    // The rest from the result and what the sum carried and overflowed.
    Value result{}, carry{}, overflow{};
    if (flags.what == Flags::logic) {
        result = a;
        carry = i32(0), overflow = i32(0);
    } else if (flags.what == Flags::add) {
        result = add(a, b);
        if (kind == 1 || kind == 4)
            carry = compare(Op::carry_add, a, b);
        if (kind == 3 || kind == 5 || kind == 6)
            overflow = compare(Op::overflow_add, a, b);
    } else {  // adc: a + b + what went in
        const auto in =
            flags.wide ? zero_extend(build_.get(Type::i32, kFlagC)) : build_.get(Type::i32, kFlagC);
        const auto first = add(a, b);
        result = add(first, in);
        if (kind == 1 || kind == 4)
            carry =
                two(Op::bit_or, compare(Op::carry_add, a, b), compare(Op::carry_add, first, in));
        if (kind == 3 || kind == 5 || kind == 6) {
            const auto bits = flags.wide ? 63 : 31;
            const auto same =
                two(Op::bit_and, complement(two(Op::bit_xor, a, b)), two(Op::bit_xor, a, result));
            overflow = trunc(shift_by(Op::shr_u, same, bits));
        }
    }
    const auto negative = [&] { return compare(Op::lt_s, result, zero()); };
    const auto none = [&] { return compare(Op::eq, result, zero()); };
    switch (kind) {
        case 0:
            return yes(none());
        case 1:
            return yes(carry);
        case 2:
            return yes(negative());
        case 3:
            return yes(overflow);
        case 4:
            return yes(two(Op::bit_and, carry, invert(none())));
        case 5:
            return yes(compare(Op::eq, negative(), overflow));
        default:
            return yes(two(Op::bit_and, compare(Op::eq, negative(), overflow), invert(none())));
    }
}

Value Lifter::condition(unsigned cond) {
    return condition_of(cond, flags_);
}

bool Lifter::data_immediate(std::uint32_t word) {
    const bool wide = bit(word, 31);
    const auto type = width(wide);
    const auto rd = field(word, 4, 0), rn = field(word, 9, 5);
    const auto pc = real_of(now_);
    switch (field(word, 25, 23)) {
        case 0:
        case 1:
            {  // ADR, ADRP
                const auto offset = sign_extend(field(word, 23, 5) << 2 | field(word, 30, 29), 21);
                const auto value = bit(word, 31) ? (pc & ~std::uint64_t{0xfff}) +
                                                       static_cast<std::uint64_t>(offset * 4096)
                                                 : pc + static_cast<std::uint64_t>(offset);
                set(rd, placed_at(value));
                return true;
            }
        case 2:
            {  // ADD, SUB, ADDS, SUBS (immediate)
                const bool subtract = bit(word, 30), sets = bit(word, 29);
                std::uint64_t by = field(word, 21, 10);
                if (bit(word, 22))
                    by <<= 12;
                const auto a = reg_or_sp(rn, wide),
                           b = wide_constant(wide, static_cast<std::int64_t>(by));
                const auto result = two(subtract ? Op::sub : Op::add, a, b);
                if (sets) {
                    set_flags({subtract ? Flags::sub : Flags::add, wide}, a, b);
                    set(rd, result);
                } else {
                    set_or_sp(rd, result);
                }
                return true;
            }
        case 3:
            return fail("a tagged address (MTE)");
        case 4:
            {  // AND, ORR, EOR, ANDS (immediate)
                const auto mask =
                    bit_mask(field(word, 22, 22), field(word, 21, 16), field(word, 15, 10), wide);
                if (!mask)
                    return fail("no such instruction");
                const auto opc = field(word, 30, 29);
                const auto op = opc == 1 ? Op::bit_or : opc == 2 ? Op::bit_xor : Op::bit_and;
                const auto result =
                    two(op, reg(rn, wide), wide_constant(wide, static_cast<std::int64_t>(*mask)));
                if (opc == 3) {
                    set_flags({Flags::logic, wide}, result, wide_constant(wide, 0));
                    set(rd, result);
                } else {
                    set_or_sp(rd, result);
                }
                return true;
            }
        case 5:
            {  // MOVN, MOVZ, MOVK
                const auto opc = field(word, 30, 29), shift = field(word, 22, 21) * 16;
                if (opc == 1 || (!wide && shift > 16))
                    return fail("no such instruction");
                const auto value = static_cast<std::uint64_t>(field(word, 20, 5)) << shift;
                if (opc == 3)
                    set(rd,
                        build_.make(Op::bits_insert, type,
                                    {reg(rd, wide), wide_constant(wide, static_cast<std::int64_t>(
                                                                            value >> shift))},
                                    shift, 16));
                else
                    set(rd,
                        wide_constant(wide, static_cast<std::int64_t>(opc == 0 ? ~value : value)));
                return true;
            }
        case 6:
            {  // SBFM, BFM, UBFM
                const auto opc = field(word, 30, 29);
                const unsigned size = wide ? 64 : 32, immr = field(word, 21, 16),
                               imms = field(word, 15, 10);
                if (opc == 3 || bit(word, 22) != wide || immr >= size || imms >= size)
                    return fail("no such instruction");
                const auto from = reg(rn, wide);
                if (opc == 1) {  // BFM: BFXIL takes a run down, BFI puts the low bits higher
                    const auto into = reg(rd, wide);
                    if (imms >= immr) {
                        const auto length = static_cast<std::uint8_t>(imms - immr + 1);
                        set(rd,
                            build_.make(Op::bits_insert, type,
                                        {into, build_.make(Op::bits_u, type, {from}, immr, length)},
                                        0, length));
                    } else {
                        set(rd, build_.make(Op::bits_insert, type, {into, from}, size - immr,
                                            static_cast<std::uint8_t>(imms + 1)));
                    }
                    return true;
                }
                const bool by_sign = opc == 0;
                if (imms >= immr) {  // SBFX, UBFX, and the shifts to the right
                    const auto length = imms - immr + 1;
                    if (imms == size - 1)
                        set(rd, shift_by(by_sign ? Op::shr_s : Op::shr_u, from, immr));
                    else if (immr == 0 && (length == 8 || length == 16 || length == 32))
                        set(rd, extend(from, by_sign, static_cast<int>(length), type));
                    else
                        set(rd, build_.make(by_sign ? Op::bits_s : Op::bits_u, type, {from}, immr,
                                            static_cast<std::uint8_t>(length)));
                    return true;
                }
                // SBFIZ, UBFIZ, and the shift to the left: the low imms + 1 bits, higher up.
                const auto length = imms + 1, up = size - immr;
                if (length + up == size)
                    set(rd, shift_by(Op::shl, from, up));
                else if (by_sign)
                    set(rd, shift_by(Op::shl,
                                     build_.make(Op::bits_s, type, {from}, 0,
                                                 static_cast<std::uint8_t>(length)),
                                     up));
                else
                    set(rd, shift_by(Op::shl,
                                     build_.make(Op::bits_u, type, {from}, 0,
                                                 static_cast<std::uint8_t>(length)),
                                     up));
                return true;
            }
        default:
            {  // EXTR
                const unsigned size = wide ? 64 : 32, at = field(word, 15, 10),
                               rm = field(word, 20, 16);
                if (field(word, 30, 29) != 0 || bit(word, 21) || bit(word, 22) != wide ||
                    at >= size)
                    return fail("no such instruction");
                const auto high = reg(rn, wide), low = reg(rm, wide);
                if (at == 0)
                    set(rd, low);
                else if (rn == rm)
                    set(rd, two(Op::rotr, low, wide_constant(wide, at)));
                else
                    set(rd, two(Op::bit_or, shift_by(Op::shr_u, low, at),
                                shift_by(Op::shl, high, size - at)));
                return true;
            }
    }
}

bool Lifter::data_register(std::uint32_t word) {
    const bool wide = bit(word, 31);
    const auto type = width(wide);
    const auto rd = field(word, 4, 0), rn = field(word, 9, 5), rm = field(word, 20, 16);
    const unsigned size = wide ? 64 : 32;
    const auto shifted = [&](Value value, unsigned how, unsigned amount) {
        constexpr std::array<Op, 4> ops{Op::shl, Op::shr_u, Op::shr_s, Op::rotr};
        return shift_by(ops[how], value, amount);
    };
    // Extended register: the lower 8, 16 or 32 bits of Rm, or all of them, widened by zeros or by
    // the sign.
    const auto extended = [&](unsigned option, unsigned left) {
        const bool by_sign = option & 4;
        const unsigned from = 8u << (option & 3);
        Value value;
        if (from >= size)
            value = reg(rm, wide);
        else if (from == 32)
            value = extend(w(rm), by_sign, 32, type);
        else
            value = extend(w(rm), by_sign, static_cast<int>(from), type);
        return shift_by(Op::shl, value, left);
    };
    if (!bit(word, 28)) {
        if (!bit(word, 24)) {  // logical (shifted register)
            const auto amount = field(word, 15, 10), how = field(word, 23, 22),
                       opc = field(word, 30, 29);
            if (amount >= size)
                return fail("no such instruction");
            auto other = shifted(reg(rm, wide), how, amount);
            if (bit(word, 21))
                other = two(Op::bit_xor, other, wide_constant(wide, -1));
            const auto op = opc == 1 ? Op::bit_or : opc == 2 ? Op::bit_xor : Op::bit_and;
            // MOV is ORR with the zero register.
            const auto result =
                opc == 1 && rn == 31 && !bit(word, 21) ? other : two(op, reg(rn, wide), other);
            if (opc == 3)
                set_flags({Flags::logic, wide}, result, wide_constant(wide, 0));
            set(rd, result);
            return true;
        }
        const bool subtract = bit(word, 30), sets = bit(word, 29);
        Value a, b;
        if (!bit(word, 21)) {  // add and subtract (shifted register)
            const auto amount = field(word, 15, 10), how = field(word, 23, 22);
            if (how == 3 || amount >= size)
                return fail("no such instruction");
            a = reg(rn, wide);
            b = shifted(reg(rm, wide), how, amount);
        } else {  // (extended register): sp may be Rn, and Rd where the flags are left
            const auto left = field(word, 12, 10);
            if (field(word, 23, 22) != 0 || left > 4)
                return fail("no such instruction");
            a = reg_or_sp(rn, wide);
            b = extended(field(word, 15, 13), left);
        }
        const auto result = two(subtract ? Op::sub : Op::add, a, b);
        if (sets)
            set_flags({subtract ? Flags::sub : Flags::add, wide}, a, b);
        if (bit(word, 21) && !sets)
            set_or_sp(rd, result);
        else
            set(rd, result);
        return true;
    }
    if (bit(word, 24)) {  // three sources
        const auto ra = field(word, 14, 10);
        const bool o0 = bit(word, 15);
        const auto kind = field(word, 23, 21);
        if (field(word, 30, 29) != 0)
            return fail("no such instruction");
        if (kind == 0) {  // MADD, MSUB
            const auto product = two(Op::mul, reg(rn, wide), reg(rm, wide));
            set(rd, rn == 31 || rm == 31 ? reg(ra, wide)
                    : ra == 31 && !o0    ? product
                                         : two(o0 ? Op::sub : Op::add, reg(ra, wide), product));
            return true;
        }
        if (!wide)
            return fail("no such instruction");
        if (kind == 1 || kind == 5) {  // SMADDL, SMSUBL, UMADDL, UMSUBL
            const bool by_sign = kind == 1;
            const auto product = two(Op::mul, extend(w(rn), by_sign, 32, Type::i64),
                                     extend(w(rm), by_sign, 32, Type::i64));
            set(rd, ra == 31 && !o0 ? product : two(o0 ? Op::sub : Op::add, x(ra), product));
            return true;
        }
        if ((kind == 2 || kind == 6) && !o0) {  // SMULH, UMULH
            set(rd, two(kind == 2 ? Op::mul_high_s : Op::mul_high_u, x(rn), x(rm)));
            return true;
        }
        return fail("no such instruction");
    }
    switch (field(word, 23, 21)) {
        case 0:
            {                                             // ADC, ADCS, SBC, SBCS
                if ((word & 0xffe07c10) == 0xba000400) {  // RMIF
                    const auto turned =
                        shift_by(Op::shr_u, two(Op::rotr, x(rn), i64(field(word, 20, 15))), 0);
                    const auto mask = static_cast<int>(word & 0xf);
                    const auto kept = two(Op::bit_and, four_bits(flags_), i32(~mask & 0xf));
                    build_.set(kNzcv,
                               two(Op::bit_or, kept, two(Op::bit_and, trunc(turned), i32(mask))));
                    flags_ = {Flags::packed};
                    return true;
                }
                if ((word & 0xffffbc1f) ==
                    0x3a00080d) {  // SETF8, SETF16: N, Z and V of the low byte or halfword
                    const int width_bits = bit(word, 14) ? 16 : 8;
                    const auto value = w(rn);
                    const auto n = build_.make(Op::bits_u, Type::i32, {value}, width_bits - 1, 1);
                    const auto z = compare(Op::eq,
                                           build_.make(Op::bits_u, Type::i32, {value}, 0,
                                                       static_cast<std::uint8_t>(width_bits)),
                                           i32(0));
                    const auto over =
                        two(Op::bit_xor, build_.make(Op::bits_u, Type::i32, {value}, width_bits, 1),
                            n);
                    const auto carry = two(Op::bit_and, four_bits(flags_), i32(2));
                    build_.set(kNzcv, two(Op::bit_or,
                                          two(Op::bit_or, shift_by(Op::shl, n, 3),
                                              shift_by(Op::shl, z, 2)),
                                          two(Op::bit_or, carry, over)));
                    flags_ = {Flags::packed};
                    return true;
                }
                if (field(word, 15, 10) != 0)
                    return fail("no such instruction");
                const bool subtract = bit(word, 30), sets = bit(word, 29);
                const auto carry = condition(2);  // CS
                const auto a = reg(rn, wide);
                auto b = reg(rm, wide);
                if (subtract)
                    b = two(Op::bit_xor, b, wide_constant(wide, -1));
                const auto result = add(add(a, b), wide ? zero_extend(carry) : carry);
                if (sets) {
                    build_.set(kFlagC, carry);
                    set_flags({Flags::adc, wide}, a, b);
                }
                set(rd, result);
                return true;
            }
        case 2:
            {  // CCMN, CCMP
                if (!bit(word, 29) || bit(word, 10) || bit(word, 4))
                    return fail("no such instruction");
                const auto held = condition(field(word, 15, 12));
                const auto a = reg(rn, wide);
                const auto b = bit(word, 11) ? wide_constant(wide, rm) : reg(rm, wide);
                build_.set(kFlagC, held);
                set_flags({bit(word, 30) ? Flags::sub : Flags::add, wide, true,
                           static_cast<std::uint8_t>(word & 0xf)},
                          a, b);
                return true;
            }
        case 4:
            {  // CSEL, CSINC, CSINV, CSNEG
                if (bit(word, 29) || field(word, 11, 10) > 1)
                    return fail("no such instruction");
                const bool invert_second = bit(word, 30), increment = bit(word, 10);
                const auto held = condition(field(word, 15, 12));
                const auto first = reg(rn, wide);
                auto second = reg(rm, wide);
                if (invert_second)
                    second = two(Op::bit_xor, second, wide_constant(wide, -1));
                if (increment)
                    second = add(second, wide_constant(wide, 1));
                set(rd, select(held, first, second));
                return true;
            }
        case 6:
            {
                const auto opcode = field(word, 15, 10);
                if (bit(word, 29))
                    return fail("no such instruction");
                if (!bit(word, 30)) {  // two sources
                    switch (opcode) {
                        case 2:
                        case 3:
                            {  // UDIV, SDIV: by nothing is nothing, as okir has it
                                set(rd, two(opcode == 2 ? Op::div_u : Op::div_s, reg(rn, wide),
                                            reg(rm, wide)));
                                return true;
                            }
                        case 8:
                        case 9:
                        case 10:
                        case 11:
                            {  // LSLV, LSRV, ASRV, RORV
                                constexpr std::array<Op, 4> ops{Op::shl, Op::shr_u, Op::shr_s,
                                                                Op::rotr};
                                set(rd, two(ops[opcode - 8], reg(rn, wide), reg(rm, wide)));
                                return true;
                            }
                        case 16:
                        case 17:
                        case 18:
                        case 19:
                        case 20:
                        case 21:
                        case 22:
                        case 23:
                            {  // CRC32B … CRC32CX
                                const auto size = static_cast<std::uint8_t>(1 << (opcode & 3));
                                if (wide != (size == 8))
                                    return fail("no such instruction");
                                const auto data = size == 8 ? x(rm) : zero_extend(w(rm));
                                const std::int64_t polynomial =
                                    opcode & 4 ? 0x82f63b78 : 0xedb88320;
                                set(rd, build_.make(Op::crc, Type::i32, {w(rn), data}, polynomial,
                                                    size));
                                return true;
                            }
                        default:
                            return fail("a pointer instruction that is not read");
                    }
                }
                const auto group = field(word, 20, 16);
                if (group == 1 &&
                    wide) {  // PACIA … XPACI: nothing is signed here, so nothing is changed
                    return true;
                }
                if (group != 0)
                    return fail("no such instruction");
                const auto value = reg(rn, wide);
                switch (opcode) {
                    case 0:
                        set(rd, one_of(Op::bit_reverse, value));
                        return true;
                    case 1:
                        {  // REV16: the bytes of every halfword
                            const auto low =
                                wide_constant(wide,
                                              static_cast<std::int64_t>(0x00ff00ff00ff00ffull));
                            set(rd,
                                two(Op::bit_or, shift_by(Op::shl, two(Op::bit_and, value, low), 8),
                                    two(Op::bit_and, shift_by(Op::shr_u, value, 8), low)));
                            return true;
                        }
                    case 2:  // REV of 32, REV32 of 64
                        if (!wide)
                            set(rd, one_of(Op::byte_swap, value));
                        else
                            set(rd, two(Op::rotr, one_of(Op::byte_swap, value), i64(32)));
                        return true;
                    case 3:
                        if (!wide)
                            return fail("no such instruction");
                        set(rd, one_of(Op::byte_swap, value));
                        return true;
                    case 4:
                        set(rd, one_of(Op::clz, value));
                        return true;
                    case 5:
                        {  // CLS: the leading bits that repeat the sign, but it
                            const auto differ =
                                two(Op::bit_xor, value, shift_by(Op::shr_s, value, size - 1));
                            set(rd, two(Op::sub, one_of(Op::clz, differ), wide_constant(wide, 1)));
                            return true;
                        }
                    default:
                        return fail("no such instruction");
                }
            }
        default:
            return fail("no such instruction");
    }
}

bool Lifter::system(std::uint32_t word) {
    const auto rt = field(word, 4, 0);
    if ((word & 0xfffff01f) == 0xd503201f)
        return true;                          // the hints: NOP, YIELD, BTI, PACIASP, …
    if ((word & 0xfffff01f) == 0xd503301f) {  // barriers: CLREX, DSB, DMB, ISB, SB
        const auto kind = field(word, 7, 5);
        if (kind == 2) {
            build_.act(Op::slot_set, Type::i64, {i64(-1)}, kMonitorAddressSlot);
            return true;
        }
        if (kind < 4)
            return fail("no such instruction");
        if (kind != 6)
            build_.act(Op::fence, Type::none, {});
        return true;
    }
    if (word == 0xd503427f || word == 0xd503447f || word == 0xd503467f)
        return true;  // SMSTOP: nothing of SME is on
    // DIT asks that the time of an instruction not depend on its data, and SSBS that no load be
    // tried ahead of a store: an engine promises neither, and they read as not set.
    if ((word & 0xfffff0ff) == 0xd503405f || (word & 0xfffff0ff) == 0xd503403f)
        return true;
    if (word == 0xd500401f) {  // CFINV
        build_.set(kNzcv, two(Op::bit_xor, four_bits(flags_), i32(2)));
        flags_ = {Flags::packed};
        return true;
    }
    switch (word & 0xffffffe0) {
        case 0xd53bd040:
            if (const auto own = system_here(); own && context_.image.systems[*own].pointed)
                set(rt, area(*own));
            else
                set(rt, build_.make(Op::slot_get, Type::i64, {}, kThreadSlot));
            return true;  // MRS TPIDR_EL0
        case 0xd53bd0a0:
            set(rt, i64(0));
            return true;  // MRS TPIDR2_EL0: there is no state of SME to keep
        case 0xd51bd0a0:
            return true;
        case 0xd51bd040:
            build_.act(Op::slot_set, Type::i64, {x(rt)}, kThreadSlot);
            return true;
        case 0xd53b4200:
            set(rt, shift_by(Op::shl, zero_extend(four_bits(flags_)), 28));
            return true;  // MRS NZCV
        case 0xd51b4200:
            {
                const auto bits = build_.make(Op::bits_u, Type::i32, {w(rt)}, 28, 4);
                build_.set(kNzcv, bits);
                flags_ = {Flags::packed};
                return true;
            }
        case 0xd53b42a0:  // DIT
        case 0xd53b42c0:  // SSBS
            set(rt, i64(0));
            return true;
        case 0xd51b42a0:
        case 0xd51b42c0:
            return true;
        case 0xd53b4400:
        case 0xd53b4420:
            set(rt, i64(0));
            return true;  // FPCR and FPSR read as 0: round to nearest, nothing recorded
        case 0xd51b4420:
            return true;  // the flags of floating point are not kept
        case 0xd51b4400:
            {  // FPCR: another rounding is not done here, so asking for one ends the program
                const auto rounding = two(Op::bit_and, x(rt), i64(0x00c00000));
                const auto asks = compare(Op::ne, rounding, i64(0));
                const auto stop = build_.block(), on = build_.block();
                build_.branch(asks, stop, on);
                build_.open(stop);
                build_.trap();
                build_.open(on);
                return true;
            }
        case 0xd53b2400:
        case 0xd53b2420:
            return fail("X: a random number of the processor's");  // RNDR, RNDRRS
        case 0xd5380000:
            return fail("X: a register that says which processor it is");  // MIDR_EL1
        case 0xd53b2520:                                                   // GCSPR_EL0
        case 0xd50b7700:  // GCSPUSHM, GCSPOPM, GCSSS1, GCSSS2
        case 0xd52b7720:
        case 0xd50b7740:
        case 0xd52b7760:
            return fail("X: a guarded stack");
        case 0xd53b4240:
        case 0xd51b4240:
            return fail("X: a register of SME");  // SVCR
        case 0xd53be000:
            set(rt, i64(1'000'000'000));
            return true;  // CNTFRQ_EL0: the counter below counts nanoseconds
        case 0xd53be040:
        case 0xd53be0c0:
            {  // CNTVCT_EL0, CNTVCTSS_EL0
                if (context_.clock == ir::kNone)
                    return fail("the counter of time, in an image that does not ask for the time");
                const std::vector<Value> none(kArguments, i64(0));
                set(rt, build_.call(context_.clock, context_.external, none));
                return true;
            }
        case 0xd53b00e0:
            set(rt, i64(0x10));
            return true;  // DCZID_EL0: DC ZVA is not to be used
        case 0xd53b0020:
            set(rt, i64(0x8444c004));
            return true;  // CTR_EL0: lines of 64 bytes
        case 0xd50b7420:
            {  // DC ZVA: 64 bytes of 0, where it is used all the same
                build_.act(Op::memory_fill, Type::none,
                           {two(Op::bit_and, x(rt), i64(-64)), i32(0), i64(64)});
                return true;
            }
        case 0xd50b7520:  // IC IVAU: what was made of code there is to be looked at again (M-33)
            build_.make(Op::atomic_add, Type::i32,
                        {i64(static_cast<std::int64_t>(ir::low::changes)), i32(1)}, 0, 4);
            return true;
        case 0xd50b7b20:
        case 0xd50b7b00:
        case 0xd50b7e20:
            return true;  // the caches: there is no code to see them
        default:
            return fail("a system register or instruction that is not read");
    }
}

}  // namespace okbc::aarch64
