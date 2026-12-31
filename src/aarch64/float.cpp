// The scalar floating-point instructions: single and double. Half precision is not read.
module okbc.aarch64;

import std;
import okbc.ir;
import :lifter;

namespace okbc::aarch64 {

Value Lifter::scalar(unsigned reg, int bytes, bool floating) {
    const auto bits = lane_of(v(reg), 0, bytes);
    return floating ? build_.make(Op::bitcast, bytes == 4 ? Type::f32 : Type::f64, {bits}) : bits;
}

void Lifter::set_scalar(unsigned reg, Value value) {
    const auto type = build_.type_of(value);
    if (type == Type::f32)
        value = build_.make(Op::bitcast, Type::i32, {value});
    if (type == Type::f64)
        value = build_.make(Op::bitcast, Type::i64, {value});
    const int bytes = build_.type_of(value) == Type::i64 ? 8 : 4;
    set_v(reg, with_lane(zero_vector(), 0, bytes, value));
}

Value Lifter::scalar_number(Value one, Value other, bool greatest) {
    const auto type = build_.type_of(one);
    const auto plain = build_.make(greatest ? Op::f_max : Op::f_min, type, {one, other});
    const auto one_is = compare(Op::f_eq, one, one), other_is = compare(Op::f_eq, other, other);
    // A quiet NaN has the highest bit of its fraction: a signalling one does not, and gives NaN.
    const auto quiet = [&](Value value) {
        const auto bits =
            build_.make(Op::bitcast, type == Type::f32 ? Type::i32 : Type::i64, {value});
        return trunc(
            build_.make(Op::bits_u, build_.type_of(bits), {bits}, type == Type::f32 ? 22 : 51, 1));
    };
    const auto take_other =
        two(Op::bit_and, two(Op::bit_and, other_is, invert(one_is)), quiet(one));
    const auto take_one =
        two(Op::bit_and, two(Op::bit_and, one_is, invert(other_is)), quiet(other));
    return select(take_other, other, select(take_one, one, plain));
}

Value Lifter::to_odd(Value value) {
    const auto nearest = build_.make(Op::f_demote, Type::f32, {value});
    const auto back = build_.make(Op::f_promote, Type::f64, {nearest});
    const auto inexact =
        two(Op::bit_and, invert(compare(Op::f_eq, back, value)), compare(Op::f_eq, value, value));
    const auto away_from_zero = compare(Op::f_lt, build_.make(Op::f_abs, Type::f64, {value}),
                                        build_.make(Op::f_abs, Type::f64, {back}));
    auto bits = build_.make(Op::bitcast, Type::i32, {nearest});
    bits = two(Op::sub, bits, away_from_zero);  // one step back towards zero
    return two(Op::bit_or, bits, inexact);
}

bool Lifter::scalar_float(std::uint32_t word) {
    const bool sf = bit(word, 31);
    const auto ptype = field(word, 23, 22), rd = field(word, 4, 0), rn = field(word, 9, 5),
               rm = field(word, 20, 16);
    const bool single = ptype == 0;
    const int bytes = single ? 4 : 8;
    const auto type = single ? Type::f32 : Type::f64;
    const auto in = [&](unsigned reg) { return scalar(reg, bytes, true); };
    const auto f1 = [&](Op op, Value one) { return build_.make(op, build_.type_of(one), {one}); };
    const auto f2 = [&](Op op, Value one, Value other) {
        return build_.make(op, build_.type_of(one), {one, other});
    };
    const auto number = [&](Value bits) { return build_.make(Op::bitcast, type, {bits}); };
    const auto constant_of = [&](double value) {
        return single ? number(i32(std::bit_cast<std::int32_t>(static_cast<float>(value))))
                      : number(i64(std::bit_cast<std::int64_t>(value)));
    };
    const auto away = [&](Value value) {  // to the nearest, ties away from zero
        const auto whole = f1(Op::f_trunc, value);
        const auto part = f1(Op::f_abs, f2(Op::f_sub, value, whole));
        const auto toward =
            select(compare(Op::f_lt, value, constant_of(0)), constant_of(-1), constant_of(1));
        return select(compare(Op::f_le, constant_of(0.5), part), f2(Op::f_add, whole, toward),
                      whole);
    };

    if ((word & 0x7f200000) == 0x1e000000) {  // fixed point
        const auto rmode = field(word, 20, 19), opcode = field(word, 18, 16),
                   scale = field(word, 15, 10);
        if (ptype > 1 || (!sf && scale < 32))
            return fail("a half-precision instruction or no such instruction");
        const double factor = std::ldexp(1.0, static_cast<int>(64 - scale));
        if (rmode == 0 && (opcode == 2 || opcode == 3)) {  // SCVTF, UCVTF
            const auto whole =
                build_.make(opcode == 2 ? Op::convert_s : Op::convert_u, type, {reg(rn, sf)});
            set_scalar(rd, f2(Op::f_div, whole, constant_of(factor)));
            return true;
        }
        if (rmode == 3 && (opcode == 0 || opcode == 1)) {  // FCVTZS, FCVTZU
            const auto scaled = f2(Op::f_mul, in(rn), constant_of(factor));
            set(rd,
                build_.make(opcode == 0 ? Op::truncate_s : Op::truncate_u, width(sf), {scaled}));
            return true;
        }
        return fail("no such instruction");
    }
    if ((word & 0x7f20fc00) == 0x1e200000) {  // between floats and integers
        const auto rmode = field(word, 20, 19), opcode = field(word, 18, 16);
        if (ptype == 2) {  // FMOV of the upper half of a vector register
            if (!sf || rmode != 1 || opcode < 6)
                return fail("no such instruction");
            if (opcode == 6)
                set(rd, lane_of(v(rn), 1, 8));
            else
                set_v(rd, with_lane(v(rd), 1, 8, x(rn)));
            return true;
        }
        if (ptype == 3)
            return fail("a half-precision instruction");
        if (!sf && ptype == 1 && rmode == 3 &&
            opcode == 6) {  // FJCVTZS: a double to 32 bits as JavaScript converts it
            const auto value = in(rn);
            const auto whole = build_.make(Op::f_trunc, Type::f64, {value});
            const auto range = constant_of(4294967296.0);
            const auto turns = build_.make(Op::f_floor, Type::f64,
                                           {build_.make(Op::f_div, Type::f64, {whole, range})});
            const auto rest =
                build_.make(Op::f_sub, Type::f64,
                            {whole, build_.make(Op::f_mul, Type::f64, {turns, range})});
            const auto made = build_.make(Op::truncate_u, Type::i32, {rest});
            set(rd, made);
            const auto back = build_.make(Op::convert_s, Type::f64, {made});
            const auto not_minus_zero =
                compare(Op::ne, build_.make(Op::bitcast, Type::i64, {value}),
                        i64(static_cast<std::int64_t>(0x8000000000000000ull)));
            build_.set(kNzcv,
                       shift_by(Op::shl,
                                two(Op::bit_and, compare(Op::f_eq, back, value), not_minus_zero),
                                2));
            flags_ = {Flags::packed};
            return true;
        }
        if (opcode == 6 || opcode == 7) {  // FMOV between the two sets of registers
            if (rmode != 0 || sf != !single)
                return fail("no such instruction");
            if (opcode == 6)
                set(rd, scalar(rn, bytes, false));
            else
                set_scalar(rd, reg(rn, sf));
            return true;
        }
        if (opcode == 2 || opcode == 3) {  // SCVTF, UCVTF
            if (rmode != 0)
                return fail("no such instruction");
            set_scalar(rd, build_.make(opcode == 2 ? Op::convert_s : Op::convert_u, type,
                                       {reg(rn, sf)}));
            return true;
        }
        const bool by_sign = (opcode & 1) == 0;
        auto value = in(rn);
        if (opcode >= 4) {  // FCVTAS, FCVTAU
            if (rmode != 0)
                return fail("no such instruction");
            value = away(value);
        } else {
            constexpr std::array<Op, 3> rounding{Op::f_nearest, Op::f_ceil, Op::f_floor};
            if (rmode < 3)
                value = f1(rounding[rmode], value);
        }
        set(rd, build_.make(by_sign ? Op::truncate_s : Op::truncate_u, width(sf), {value}));
        return true;
    }
    if (sf)
        return fail("no such instruction");
    if ((word & 0xff000000) == 0x1f000000) {  // FMADD, FMSUB, FNMADD, FNMSUB
        if (ptype > 1)
            return fail("a half-precision instruction");
        const bool negates = bit(word, 21), subtracts = bit(word, 15);
        const auto ra = field(word, 14, 10);
        auto first = in(rn), third = in(ra);
        const auto second = in(rm);
        if (negates != subtracts)
            first = f1(Op::f_neg, first);
        if (negates)
            third = f1(Op::f_neg, third);
        set_scalar(rd, build_.make(Op::f_fma, type, {first, second, third}));
        return true;
    }
    if (ptype > 1) {
        // FCVT from half precision is the one instruction of it that code without half types still
        // meets; not read.
        return fail("a half-precision instruction");
    }
    if ((word & 0xff207c00) == 0x1e204000) {  // one source
        const auto opcode = field(word, 20, 15);
        const auto value = in(rn);
        switch (opcode) {
            case 0:
                set_scalar(rd, value);
                return true;
            case 1:
                set_scalar(rd, f1(Op::f_abs, value));
                return true;
            case 2:
                set_scalar(rd, f1(Op::f_neg, value));
                return true;
            case 3:
                set_scalar(rd, f1(Op::f_sqrt, value));
                return true;
            case 4:
                if (single)
                    return fail("no such instruction");
                set_scalar(rd, build_.make(Op::f_demote, Type::f32, {value}));
                return true;
            case 5:
                if (!single)
                    return fail("no such instruction");
                set_scalar(rd, build_.make(Op::f_promote, Type::f64, {value}));
                return true;
            case 8:
                set_scalar(rd, f1(Op::f_nearest, value));
                return true;  // FRINTN
            case 9:
                set_scalar(rd, f1(Op::f_ceil, value));
                return true;  // FRINTP
            case 10:
                set_scalar(rd, f1(Op::f_floor, value));
                return true;  // FRINTM
            case 11:
                set_scalar(rd, f1(Op::f_trunc, value));
                return true;  // FRINTZ
            case 12:
                set_scalar(rd, away(value));
                return true;  // FRINTA
            case 14:
            case 15:
                set_scalar(rd, f1(Op::f_nearest, value));
                return true;  // FRINTX, FRINTI
            default:
                return fail("no such instruction");
        }
    }
    if ((word & 0xff203c00) == 0x1e202000) {  // FCMP, FCMPE
        if (field(word, 15, 14) != 0 || field(word, 2, 0) != 0)
            return fail("no such instruction");
        auto one = in(rn);
        auto other = bit(word, 3) ? constant_of(0) : in(rm);
        if (single)
            one = build_.make(Op::f_promote, Type::f64, {one}),
            other = build_.make(Op::f_promote, Type::f64, {other});
        set_flags({Flags::floats, !single}, one, other);
        return true;
    }
    if ((word & 0xff201c00) == 0x1e201000) {  // FMOV (immediate)
        if (field(word, 9, 5) != 0)
            return fail("no such instruction");
        const std::uint64_t eight = field(word, 20, 13);
        const std::uint64_t sign = eight >> 7, exponent_bit = eight >> 6 & 1, rest = eight & 0x3f;
        if (single)
            set_scalar(rd, i32(static_cast<std::int32_t>(
                               sign << 31 | (exponent_bit ^ 1) << 30 |
                               (exponent_bit ? std::uint64_t{0x1f} : 0) << 25 | rest << 19)));
        else
            set_scalar(rd, i64(static_cast<std::int64_t>(
                               sign << 63 | (exponent_bit ^ 1) << 62 |
                               (exponent_bit ? std::uint64_t{0xff} : 0) << 54 | rest << 48)));
        return true;
    }
    switch (field(word, 11, 10)) {
        case 1:
            {  // FCCMP, FCCMPE
                const auto held = condition(field(word, 15, 12));
                auto one = in(rn), other = in(rm);
                if (single)
                    one = build_.make(Op::f_promote, Type::f64, {one}),
                    other = build_.make(Op::f_promote, Type::f64, {other});
                build_.set(kFlagC, held);
                set_flags({Flags::floats, !single, true, static_cast<std::uint8_t>(word & 0xf)},
                          one, other);
                return true;
            }
        case 2:
            {  // two sources
                const auto opcode = field(word, 15, 12);
                const auto one = in(rn), other = in(rm);
                switch (opcode) {
                    case 0:
                        set_scalar(rd, f2(Op::f_mul, one, other));
                        return true;
                    case 1:
                        set_scalar(rd, f2(Op::f_div, one, other));
                        return true;
                    case 2:
                        set_scalar(rd, f2(Op::f_add, one, other));
                        return true;
                    case 3:
                        set_scalar(rd, f2(Op::f_sub, one, other));
                        return true;
                    case 4:
                        set_scalar(rd, f2(Op::f_max, one, other));
                        return true;
                    case 5:
                        set_scalar(rd, f2(Op::f_min, one, other));
                        return true;
                    case 6:
                        set_scalar(rd, scalar_number(one, other, true));
                        return true;
                    case 7:
                        set_scalar(rd, scalar_number(one, other, false));
                        return true;
                    case 8:
                        set_scalar(rd, f1(Op::f_neg, f2(Op::f_mul, one, other)));
                        return true;
                    default:
                        return fail("no such instruction");
                }
            }
        case 3:
            {  // FCSEL
                const auto held = condition(field(word, 15, 12));
                set_scalar(rd, select(held, in(rn), in(rm)));
                return true;
            }
        default:
            return fail("no such instruction");
    }
}

}  // namespace okbc::aarch64
