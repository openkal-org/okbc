// The scalar floating-point instructions: single and double, and the conversions from and to half.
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

Value Lifter::from_half(Value bits) {
    const auto at = [&](std::int64_t value) { return i32(value); };
    const auto number = [&](Value of) { return build_.make(Op::bitcast, Type::f32, {of}); };
    constexpr std::int64_t kExponent = 0x0f800000;       // of a half, as it lies in a single
    constexpr std::int64_t kFurther = (127 - 15) << 23;  // from its bias to a single's
    const auto shifted = shift_by(Op::shl, two(Op::bit_and, bits, at(0x7fff)), 13);
    const auto exponent = two(Op::bit_and, shifted, at(kExponent));
    const auto usual = two(Op::add, shifted, at(kFurther));
    // An infinity, and what is no number: the highest bit of its fraction is set, as of any result.
    const auto is_none = compare(Op::lt_u, at(kExponent), shifted);
    const auto endless =
        two(Op::bit_or, two(Op::add, usual, at(kFurther)), select(is_none, at(0x00400000), at(0)));
    // One without the leading digit: counted as a whole number of the least step.
    const auto least = build_.make(Op::bitcast, Type::i32,
                                   {build_.make(Op::f_sub, Type::f32,
                                                {number(two(Op::add, usual, at(1 << 23))),
                                                 number(at(113 << 23))})});
    const auto made = select(compare(Op::eq, exponent, at(kExponent)), endless,
                             select(compare(Op::eq, exponent, at(0)), least, usual));
    const auto sign = shift_by(Op::shl, two(Op::bit_and, bits, at(0x8000)), 16);
    return number(two(Op::bit_or, made, sign));
}

Value Lifter::to_half(Value value) {
    const bool single = build_.type_of(value) == Type::f32;
    const auto type = single ? Type::i32 : Type::i64;
    const int fraction = single ? 23 : 52, bias = single ? 127 : 1023, width = single ? 32 : 64,
              dropped = fraction - 10;
    const auto at = [&](std::int64_t of) { return build_.constant(type, of); };
    const auto power = [&](std::int64_t exponent) { return at(exponent << fraction); };
    const auto number = [&](Value of) {
        return build_.make(Op::bitcast, build_.type_of(value), {of});
    };
    const auto bits = build_.make(Op::bitcast, type, {value});
    const auto size = two(Op::bit_and, bits, at(single ? 0x7fffffff : 0x7fffffffffffffff));
    const auto none =
        two(Op::bit_or, two(Op::bit_and, shift_by(Op::shr_u, size, dropped), at(0x3ff)),
            at(0x7e00));
    // Below the least with a leading digit: added to a power of two whose last digit is the least
    // step of a half, so that the sum is rounded as it is to be.
    const auto whole = power(bias + fraction - 24);
    const auto small = two(Op::sub,
                           build_.make(Op::bitcast, type,
                                       {build_.make(Op::f_add, build_.type_of(value),
                                                    {number(size), number(whole)})}),
                           whole);
    const auto odd = two(Op::bit_and, shift_by(Op::shr_u, size, dropped), at(1));
    const auto rounded = two(Op::add,
                             two(Op::add, size,
                                 at(((std::int64_t{15} - bias) * (std::int64_t{1} << fraction)) +
                                    (std::int64_t{1} << (dropped - 1)) - 1)),
                             odd);
    const auto usual = shift_by(Op::shr_u, rounded, dropped);
    const auto made =
        select(compare(Op::lt_u, power(2 * bias + 1), size), none,
               select(compare(Op::le_u, power(bias + 16), size), at(0x7c00),
                      select(compare(Op::lt_u, size, power(bias - 14)), small, usual)));
    const auto sign = two(Op::bit_and, shift_by(Op::shr_u, bits, width - 16), at(0x8000));
    const auto both = two(Op::bit_or, made, sign);
    return single ? both : trunc(both);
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
            return fail(ptype > 1 ? "X: an instruction of half precision" : "no such instruction");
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
            return fail("X: an instruction of half precision");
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
            return fail("X: an instruction of half precision");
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
    // FCVT from half precision: every processor has it, and its way back, and the arithmetic in
    // half precision is an extension.
    if ((word & 0xffff7c00) == 0x1ee24000) {
        const auto made = from_half(scalar(rn, 2, false));
        set_scalar(rd, bit(word, 15) ? build_.make(Op::f_promote, Type::f64, {made}) : made);
        return true;
    }
    if (ptype > 1)
        return fail("X: an instruction of half precision");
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
            case 7:
                set_scalar(rd, to_half(value));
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
