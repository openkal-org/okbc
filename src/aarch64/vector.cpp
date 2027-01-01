// The SIMD instructions (AdvSIMD), vector and scalar. A scalar one is the vector one with the
// lowest lane kept.
module okbc.aarch64;

import std;
import okbc.ir;
import :lifter;

namespace okbc::aarch64 {

bool Lifter::vector(std::uint32_t word) {
    if (const auto done = crypto(word))
        return *done;
    if ((word & 0x5e000000) == 0x1e000000)
        return scalar_float(word);
    const bool scalar = field(word, 31, 30) == 1 && bit(word, 28);
    const bool plain = !bit(word, 31) && !bit(word, 28);
    if (!scalar && !plain)
        return fail("a SIMD instruction that is not read");
    if (plain && (word & 0xbfe08400) == 0x2e000000)
        return vector_permute(word);  // EXT
    if (plain && (word & 0xbf208c00) == 0x0e000800)
        return vector_permute(word);  // ZIP, UZP, TRN
    if (plain && (word & 0xbfe08c00) == 0x0e000000)
        return vector_table(word);
    if (plain && (word & 0x9f20fc00) == 0x0e009400) {  // SDOT, UDOT
        if (field(word, 23, 22) != 2)
            return fail("no such instruction");
        const auto rd = field(word, 4, 0);
        const auto one = v(field(word, 9, 5)), other = v(field(word, 20, 16));
        finish(rd, in_lanes(Op::lanes_add, v(rd), dot(one, other, !bit(word, 29)), 4),
               bit(word, 30) ? 16 : 8);
        return true;
    }
    if ((word & 0x1fe08400) == 0x0e000400 || (scalar && (word & 0x1fe08400) == 0x1e000400))
        return vector_copy(word);
    const auto group = field(word, 28, 24) & 0x0f;  // 1110 or 1111, a scalar's 11110 and 11111
    if (group == 0x0e) {
        if (bit(word, 21)) {
            if (bit(word, 10))
                return vector_three(word);
            if (field(word, 11, 10) == 0)
                return vector_long(word);
            if (field(word, 20, 17) == 0)
                return vector_two(word);
            if (field(word, 20, 17) == 8)
                return vector_across(word);
        }
        return fail("a SIMD instruction that is not read");
    }
    if (bit(word, 10)) {
        if (bit(word, 23))
            return fail("a SIMD instruction that is not read");
        if (field(word, 22, 19) == 0)
            return scalar ? fail("a SIMD instruction that is not read") : vector_immediate(word);
        return vector_shift(word);
    }
    return vector_element(word);
}

// The lane `index` of the vector in every lane.
Value Lifter::spread(Value of, int index, int lane) {
    std::array<std::uint8_t, 16> names{};
    for (int i = 0; i < 16; ++i)
        names[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(index * lane + i % lane);
    return build_.shuffle(of, of, names);
}

bool Lifter::vector_copy(std::uint32_t word) {
    const bool q = bit(word, 30), other = bit(word, 29), scalar = bit(word, 28);
    const auto imm5 = field(word, 20, 16), imm4 = field(word, 14, 11), rd = field(word, 4, 0),
               rn = field(word, 9, 5);
    const int size = std::countr_zero(imm5 | 32);
    if (size > 3)
        return fail("no such instruction");
    const int lane = 1 << size, index = static_cast<int>(imm5 >> (size + 1));
    const auto from_register = [&] { return lane == 8 ? x(rn) : w(rn); };
    const auto splat = [&](Value value) {
        return build_.make(Op::splat, Type::v128, {value}, 0, static_cast<std::uint8_t>(lane));
    };
    if (scalar) {  // DUP (element) into a scalar
        if (other || imm4 != 0)
            return fail("no such instruction");
        finish(rd, spread(v(rn), index, lane), lane);
        return true;
    }
    if (other) {  // INS (element)
        if (!q)
            return fail("no such instruction");
        set_v(rd,
              with_lane(v(rd), index, lane, lane_of(v(rn), static_cast<int>(imm4 >> size), lane)));
        return true;
    }
    switch (imm4) {
        case 0:
        case 1:  // DUP (element), DUP (general)
            if (size == 3 && !q)
                return fail("no such instruction");
            finish(rd, imm4 == 0 ? spread(v(rn), index, lane) : splat(from_register()), q ? 16 : 8);
            return true;
        case 3:  // INS (general)
            if (!q)
                return fail("no such instruction");
            set_v(rd, with_lane(v(rd), index, lane, from_register()));
            return true;
        case 5:
            {  // SMOV
                if (size > 2 || (size == 2 && !q))
                    return fail("no such instruction");
                const auto value = lane_of(v(rn), index, lane, true);
                if (q)
                    set(rd, extend(value, true, 32, Type::i64));
                else
                    set(rd, value);
                return true;
            }
        case 7:  // UMOV
            if ((size == 3) != q)
                return fail("no such instruction");
            set(rd, lane_of(v(rn), index, lane));
            return true;
        default:
            return fail("no such instruction");
    }
}

bool Lifter::vector_immediate(std::uint32_t word) {
    const bool q = bit(word, 30), other = bit(word, 29);
    const auto cmode = field(word, 15, 12), rd = field(word, 4, 0);
    if (bit(word, 11))
        return fail("X: an instruction of half precision");
    const std::uint64_t eight = field(word, 18, 16) << 5 | field(word, 9, 5);
    const auto twice = [](std::uint64_t value) { return value | value << 32; };
    std::uint64_t pattern = 0;
    bool combines = false, inverts = false;
    if (cmode < 8)
        pattern = twice(eight << (8 * (cmode >> 1))), combines = cmode & 1, inverts = other;
    else if (cmode < 12)
        pattern = twice((eight << (8 * ((cmode >> 1) & 1))) * 0x00010001u), combines = cmode & 1,
        inverts = other;
    else if (cmode < 14)
        pattern = twice(cmode & 1 ? eight << 16 | 0xffff : eight << 8 | 0xff), inverts = other;
    else if (cmode == 14) {
        if (other)
            for (int i = 0; i < 8; ++i)
                pattern |= (eight >> i & 1 ? std::uint64_t{0xff} : 0) << (8 * i);
        else
            pattern = eight * 0x0101010101010101ull;
    } else {  // FMOV: the immediate of a float
        const std::uint64_t sign = eight >> 7, exponent_bit = eight >> 6 & 1, rest = eight & 0x3f;
        if (other) {
            if (!q)
                return fail("no such instruction");
            pattern = sign << 63 | (exponent_bit ^ 1) << 62 |
                      (exponent_bit ? std::uint64_t{0xff} : 0) << 54 | rest << 48;
        } else {
            pattern = twice(sign << 31 | (exponent_bit ^ 1) << 30 |
                            (exponent_bit ? std::uint64_t{0x1f} : 0) << 25 | rest << 19);
        }
    }
    if (inverts && !combines)
        pattern = ~pattern;
    std::array<std::uint8_t, 16> bytes{};
    for (int i = 0; i < (q ? 16 : 8); ++i)
        bytes[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(pattern >> (8 * (i & 7)));
    const auto value = build_.vector(bytes);
    if (!combines) {
        set_v(rd, value);
        return true;
    }
    finish(rd, bitwise(other ? Op::vector_andnot : Op::vector_or, v(rd), value), q ? 16 : 8);
    return true;
}

bool Lifter::vector_shift(std::uint32_t word) {
    const bool q = bit(word, 30), u = bit(word, 29), scalar = bit(word, 28);
    const auto opcode = field(word, 15, 11), rd = field(word, 4, 0), rn = field(word, 9, 5),
               immediate = field(word, 22, 16);
    const int size = 31 - std::countl_zero(static_cast<std::uint32_t>(field(word, 22, 19)));
    const int lane = 1 << size, bits = 8 * lane;
    const auto right = 2 * bits - static_cast<int>(immediate),
               left = static_cast<int>(immediate) - bits;
    const auto amount = [&](int by) { return i32(by); };
    // A shift right by the whole width: nothing is left, or the sign alone.
    const auto down = [&](Value value, int by, bool by_sign, int width_lane) {
        if (by >= 8 * width_lane) {
            if (!by_sign)
                return zero_vector();
            by = 8 * width_lane - 1;
        }
        return build_.make(by_sign ? Op::lanes_shr_s : Op::lanes_shr_u, Type::v128,
                           {value, amount(by)}, 0, static_cast<std::uint8_t>(width_lane));
    };
    const auto rounded = [&](Value value, int by, bool by_sign, int width_lane) {
        // (value >> by) rounded: add the bit just below, which cannot overflow as adding before
        // would.
        const auto one = build_.make(Op::splat, Type::v128, {width_lane == 8 ? i64(1) : i32(1)}, 0,
                                     static_cast<std::uint8_t>(width_lane));
        const auto below = bitwise(Op::vector_and, down(value, by - 1, false, width_lane), one);
        return in_lanes(Op::lanes_add, down(value, by, by_sign, width_lane), below, width_lane);
    };
    const int keep = scalar ? lane : q ? 16 : 8;
    if (opcode <= 8 || opcode == 10) {
        if (size == 3 && !q && !scalar)
            return fail("no such instruction");
        const auto source = v(rn);
        switch (opcode) {
            case 0:
                finish(rd, down(source, right, !u, lane), keep);
                return true;  // SSHR, USHR
            case 2:
                finish(rd, in_lanes(Op::lanes_add, v(rd), down(source, right, !u, lane), lane),
                       keep);
                return true;  // SSRA, USRA
            case 4:
                finish(rd, rounded(source, right, !u, lane), keep);
                return true;  // SRSHR, URSHR
            case 6:
                finish(rd, in_lanes(Op::lanes_add, v(rd), rounded(source, right, !u, lane), lane),
                       keep);
                return true;  // SRSRA, URSRA
            case 8:
                {  // SRI
                    if (!u)
                        return fail("no such instruction");
                    const auto ones =
                        build_.make(Op::splat, Type::v128, {lane == 8 ? i64(-1) : i32(-1)}, 0,
                                    static_cast<std::uint8_t>(lane));
                    const auto kept =
                        bitwise(Op::vector_andnot, v(rd), down(ones, right, false, lane));
                    finish(rd, bitwise(Op::vector_or, kept, down(source, right, false, lane)),
                           keep);
                    return true;
                }
            case 10:
                {  // SHL, SLI
                    const auto up = build_.make(Op::lanes_shl, Type::v128, {source, amount(left)},
                                                0, static_cast<std::uint8_t>(lane));
                    if (!u) {
                        finish(rd, up, keep);
                        return true;
                    }
                    const auto ones =
                        build_.make(Op::splat, Type::v128, {lane == 8 ? i64(-1) : i32(-1)}, 0,
                                    static_cast<std::uint8_t>(lane));
                    const auto taken = build_.make(Op::lanes_shl, Type::v128, {ones, amount(left)},
                                                   0, static_cast<std::uint8_t>(lane));
                    finish(rd, bitwise(Op::vector_or, bitwise(Op::vector_andnot, v(rd), taken), up),
                           keep);
                    return true;
                }
            default:
                break;
        }
        return fail("no such instruction");
    }
    if (opcode >= 16 && opcode <= 19) {  // narrowing: SHRN, RSHRN, SQSHRUN, SQSHRN, UQSHRN, …
        if (size == 3)
            return fail("no such instruction");
        const bool rounds = opcode & 1, saturates = opcode >= 18 || u;
        const bool by_sign = saturates && (opcode >= 18 ? !u : true);
        const auto source = v(rn);
        const int wide_lane = lane * 2;
        auto shifted = rounds ? rounded(source, right, by_sign, wide_lane)
                              : down(source, right, by_sign, wide_lane);
        Op narrowing = Op::narrow;
        if (saturates) {
            if (opcode >= 18 &&
                u) {  // unsigned in and out: held down first, the narrowing then changes nothing
                const auto most =
                    build_.make(Op::splat, Type::v128,
                                {wide_lane == 8 ? i64(0xffff'ffff) : i32((1 << bits) - 1)}, 0,
                                static_cast<std::uint8_t>(wide_lane));
                if (wide_lane == 8)
                    shifted =
                        build_.make(Op::bit_select, Type::v128,
                                    {in_lanes(Op::lanes_lt_u, shifted, most, 8), shifted, most});
                else
                    shifted = in_lanes(Op::lanes_min_u, shifted, most, wide_lane);
            } else {
                narrowing = opcode >= 18 ? Op::narrow_s : Op::narrow_u;
            }
        }
        const auto narrowed = in_lanes(narrowing, shifted, zero_vector(), wide_lane);
        if (scalar)
            finish(rd, narrowed, lane);
        else if (q)
            set_v(rd, upper_half_into(v(rd), narrowed));
        else
            finish(rd, narrowed, 8);
        return true;
    }
    if (opcode == 20) {  // SSHLL, USHLL
        if (size == 3 || scalar)
            return fail("no such instruction");
        const auto op =
            q ? (u ? Op::widen_high_u : Op::widen_high_s) : (u ? Op::widen_low_u : Op::widen_low_s);
        const auto widened = in_lanes(op, v(rn), lane * 2);
        set_v(rd, left ? build_.make(Op::lanes_shl, Type::v128, {widened, amount(left)}, 0,
                                     static_cast<std::uint8_t>(lane * 2))
                       : widened);
        return true;
    }
    if (opcode == 28 || opcode == 31) {  // SCVTF, UCVTF, FCVTZS, FCVTZU (fixed point)
        if (size < 2 || (size == 3 && !q && !scalar))
            return fail("no such instruction");
        const double factor = std::ldexp(1.0, opcode == 28 ? -right : right);
        const auto one = lane == 4 ? build_.make(Op::bitcast, Type::i32,
                                                 {build_.make(Op::constant, Type::f32, {},
                                                              std::bit_cast<std::int32_t>(
                                                                  static_cast<float>(factor)))})
                                   : i64(std::bit_cast<std::int64_t>(factor));
        const auto scale =
            build_.make(Op::splat, Type::v128, {one}, 0, static_cast<std::uint8_t>(lane));
        if (opcode == 28) {
            const auto whole = in_lanes(u ? Op::convert_u : Op::convert_s, v(rn), lane);
            finish(rd, in_lanes(Op::f_mul, whole, scale, lane), keep);
        } else {
            const auto scaled = in_lanes(Op::f_mul, v(rn), scale, lane);
            finish(rd, in_lanes(u ? Op::truncate_u : Op::truncate_s, scaled, lane), keep);
        }
        return true;
    }
    if (opcode == 12 || opcode == 14) {  // SQSHLU, SQSHL, UQSHL by an immediate
        if ((opcode == 12 && !u) || (size == 3 && !q && !scalar))
            return fail("no such instruction");
        const bool by_sign = opcode == 14 && !u;
        auto source = v(rn);
        if (opcode == 12)
            source = bitwise(Op::vector_andnot, source,
                             in_lanes(Op::lanes_lt_s, source, zero_vector(),
                                      lane));  // a negative one gives 0
        const auto up = lanes_by(Op::lanes_shl, source, left, lane);
        const auto held =
            in_lanes(Op::lanes_eq,
                     lanes_by(by_sign ? Op::lanes_shr_s : Op::lanes_shr_u, up, left, lane), source,
                     lane);
        if (!by_sign) {
            finish(rd, bitwise(Op::vector_or, up, build_.make(Op::vector_not, Type::v128, {held})),
                   keep);
            return true;
        }
        const auto limit =
            bitwise(Op::vector_xor, lanes_by(Op::lanes_shr_s, source, bits - 1, lane),
                    splat_of(static_cast<std::int64_t>((std::uint64_t{1} << (bits - 1)) - 1),
                             lane));
        finish(rd, build_.make(Op::bit_select, Type::v128, {held, up, limit}), keep);
        return true;
    }
    return fail("a saturating shift that is not read");
}

Value Lifter::upper_half_into(Value low, Value narrowed) {
    std::array<std::uint8_t, 16> names{};
    for (std::uint8_t i = 0; i < 16; ++i)
        names[i] = static_cast<std::uint8_t>(i < 8 ? i : 16 + i - 8);
    return build_.shuffle(low, narrowed, names);
}

bool Lifter::vector_permute(std::uint32_t word) {
    const bool q = bit(word, 30);
    const auto rd = field(word, 4, 0), rn = field(word, 9, 5), rm = field(word, 20, 16);
    const int total = q ? 16 : 8;
    std::array<std::uint8_t, 16> names{};
    names.fill(32);
    if (bit(word, 29)) {  // EXT
        const int from = static_cast<int>(field(word, 14, 11));
        if (!q && from >= 8)
            return fail("no such instruction");
        for (int i = 0; i < total; ++i)
            names[static_cast<std::size_t>(i)] =
                static_cast<std::uint8_t>(i + from < total ? i + from : 16 + i + from - total);
    } else {
        const auto opcode = field(word, 14, 12);
        const int lane = 1 << field(word, 23, 22), count = total / lane;
        if (lane > total / 2 || (opcode & 3) == 0 || bit(word, 15))
            return fail("no such instruction");
        const bool second = opcode & 4;
        for (int i = 0; i < count; ++i) {
            int source = 0;  // an element of Rn, or from `count` on of Rm
            switch (opcode & 3) {
                case 1:
                    source = 2 * i + second;
                    break;  // UZP
                case 2:
                    source = (i & ~1) + second + (i & 1 ? count : 0);
                    break;  // TRN
                default:
                    source = (second ? count / 2 : 0) + i / 2 + (i & 1 ? count : 0);
                    break;  // ZIP
            }
            for (int k = 0; k < lane; ++k)
                names[static_cast<std::size_t>(i * lane + k)] = static_cast<std::uint8_t>(
                    source < count ? source * lane + k : 16 + (source - count) * lane + k);
        }
    }
    const auto first = v(rn), other = v(rm);
    set_v(rd, build_.shuffle(first, other, names));
    return true;
}

bool Lifter::vector_table(std::uint32_t word) {
    const bool q = bit(word, 30), keeps = bit(word, 12);
    const auto rd = field(word, 4, 0), rn = field(word, 9, 5), rm = field(word, 20, 16),
               length = field(word, 14, 13) + 1;
    const auto names = v(rm);
    const auto bytes_of = [&](int value) {
        return build_.make(Op::splat, Type::v128, {i32(value)}, 0, 1);
    };
    Value out{};
    for (std::uint32_t i = 0; i < length; ++i) {
        // A name past this register's 16 bytes wraps to 16 or more, and picks 0.
        const auto here =
            i ? in_lanes(Op::lanes_sub, names, bytes_of(static_cast<int>(16 * i)), 1) : names;
        const auto picked = bitwise(Op::pick, v((rn + i) % 32), here);
        out = i ? bitwise(Op::vector_or, out, picked) : picked;
    }
    if (keeps) {
        const auto inside =
            in_lanes(Op::lanes_lt_u, names, bytes_of(static_cast<int>(16 * length)), 1);
        out = build_.make(Op::bit_select, Type::v128, {inside, out, v(rd)});
    }
    finish(rd, out, q ? 16 : 8);
    return true;
}

// The pairs of the lanes of (one, other), the lower ones taken together: `op` of each pair.
std::pair<Value, Value> Lifter::pairs_of(Value one, Value other, int lane, bool whole) {
    const int total = whole ? 16 : 8, count = total / lane;
    std::array<std::uint8_t, 16> evens{}, odds{};
    evens.fill(32), odds.fill(32);
    for (int i = 0; i < count; ++i)
        for (int k = 0; k < lane; ++k) {
            const auto at = [&](int element) {
                return static_cast<std::uint8_t>(
                    element < count ? element * lane + k : 16 + (element - count) * lane + k);
            };
            evens[static_cast<std::size_t>(i * lane + k)] = at(2 * i);
            odds[static_cast<std::size_t>(i * lane + k)] = at(2 * i + 1);
        }
    const auto first = build_.shuffle(one, other, evens), second = build_.shuffle(one, other, odds);
    return {first, second};
}

Value Lifter::pairwise(Value one, Value other, int lane, Op op, bool whole) {
    const auto [first, second] = pairs_of(one, other, lane, whole);
    return in_lanes(op, first, second, lane);
}

Value Lifter::saturating(Value one, Value other, int lane, bool adds, bool by_sign) {
    if (lane <= 2)
        return in_lanes(adds ? (by_sign ? Op::lanes_add_sat_s : Op::lanes_add_sat_u)
                             : (by_sign ? Op::lanes_sub_sat_s : Op::lanes_sub_sat_u),
                        one, other, lane);
    const auto made = in_lanes(adds ? Op::lanes_add : Op::lanes_sub, one, other, lane);
    if (!by_sign) {
        // A sum below what was added to has wrapped; a difference of less than what is taken is
        // below 0.
        if (adds)
            return bitwise(Op::vector_or, made, in_lanes(Op::lanes_lt_u, made, one, lane));
        return bitwise(Op::vector_andnot, made, in_lanes(Op::lanes_lt_u, one, other, lane));
    }
    const int bits = 8 * lane;
    const auto signs = bitwise(Op::vector_and, bitwise(Op::vector_xor, one, made),
                               bitwise(Op::vector_xor, adds ? made : one, other));
    const auto over = in_lanes(Op::lanes_lt_s, signs, zero_vector(), lane);
    const auto limit =
        bitwise(Op::vector_xor, lanes_by(Op::lanes_shr_s, one, bits - 1, lane),
                splat_of(static_cast<std::int64_t>((std::uint64_t{1} << (bits - 1)) - 1), lane));
    return build_.make(Op::bit_select, Type::v128, {over, limit, made});
}

// Each lane of `one` shifted by the signed byte at the bottom of the same lane of `other`: left
// where that is not below 0, else right. A saturating one holds what a shift to the left would lose
// to the range of the lane; a rounding one adds the last bit a shift to the right lets go.
Value Lifter::shifted_by(Value one, Value other, int lane, int count, bool by_sign, bool rounds,
                         bool saturates) {
    const int bits = 8 * lane;
    const auto type = lane == 8 ? Type::i64 : Type::i32;
    const auto of = [&](std::int64_t value) { return constant(type, value); };
    Value out = zero_vector();
    for (int i = 0; i < count; ++i) {
        const auto value = lane_of(one, i, lane, by_sign && lane < 4);
        const auto by = extend(trunc(lane_of(other, i, lane)), true, 8, Type::i32);
        const auto up = lane == 8 ? extend(by, true, 32, Type::i64) : by;
        const auto down = two(Op::sub, of(0), up);
        const auto fits = compare(Op::lt_u, up, of(bits));
        auto left = select(fits, two(Op::shl, value, up), of(0));
        if (saturates) {  // what was lost shows on the way back
            const auto kept = lane < 4 ? extend(left, by_sign, bits, type) : left;
            const auto lost =
                select(fits, compare(Op::ne, two(by_sign ? Op::shr_s : Op::shr_u, kept, up), value),
                       compare(Op::ne, value, of(0)));
            const auto limit =
                by_sign ? two(Op::bit_xor, two(Op::shr_s, value, of(lane == 8 ? 63 : 31)),
                              of(static_cast<std::int64_t>((std::uint64_t{1} << (bits - 1)) - 1)))
                        : of(-1);
            left = select(lost, limit, left);
        }
        const auto within = compare(Op::lt_u, down, of(bits));
        const auto beyond = by_sign ? two(Op::shr_s, value, of(bits - 1)) : of(0);
        auto right = select(within, two(by_sign ? Op::shr_s : Op::shr_u, value, down), beyond);
        if (rounds) {
            const auto from = two(Op::sub, down, of(1));
            const auto last = two(Op::bit_and, two(Op::shr_u, value, from), of(1));
            right = select(compare(Op::lt_u, from, of(bits)), two(Op::add, right, last), of(0));
        }
        out = with_lane(out, i, lane, select(compare(Op::lt_s, by, i32(0)), right, left));
    }
    return out;
}

// The high half of twice the product, held to the range: what only the least value times itself
// leaves.
Value Lifter::doubling_high(Value one, Value other, int lane, bool rounds) {
    if (lane == 2 && rounds)
        return build_.make(Op::lanes_q15, Type::v128, {one, other}, 0, 2);
    const int wide_lane = lane * 2, bits = 8 * lane;
    const auto half = [&](Op widening) {
        auto product = in_lanes(Op::lanes_mul, in_lanes(widening, one, wide_lane),
                                in_lanes(widening, other, wide_lane), wide_lane);
        if (rounds)
            product = in_lanes(Op::lanes_add, product,
                               splat_of(std::int64_t{1} << (bits - 2), wide_lane), wide_lane);
        return lanes_by(Op::lanes_shr_s, product, bits - 1, wide_lane);
    };
    return in_lanes(Op::narrow_s, half(Op::widen_low_s), half(Op::widen_high_s), wide_lane);
}

// The product without carries of the low `bits` of `other` with `one`, lane by lane.
Value Lifter::carryless(Value one, Value other, int lane, int bits) {
    Value out = zero_vector();
    for (int k = 0; k < bits; ++k) {
        const auto has = in_lanes(Op::lanes_neg,
                                  bitwise(Op::vector_and, lanes_by(Op::lanes_shr_u, other, k, lane),
                                          splat_of(1, lane)),
                                  lane);
        out = bitwise(Op::vector_xor, out,
                      bitwise(Op::vector_and, lanes_by(Op::lanes_shl, one, k, lane), has));
    }
    return out;
}

// Each lane of 32 bits takes the sum of the products of the four bytes it holds of each.
Value Lifter::dot(Value one, Value other, bool by_sign) {
    const auto half = [&](Op widening) {
        return build_.make(Op::lanes_dot, Type::v128,
                           {in_lanes(widening, one, 2), in_lanes(widening, other, 2)}, 0, 4);
    };
    const auto low = half(by_sign ? Op::widen_low_s : Op::widen_low_u),
               high = half(by_sign ? Op::widen_high_s : Op::widen_high_u);
    return pairwise(low, high, 4, Op::lanes_add, true);
}

// The product, but 2 with the sign of the two where one is 0 and the other infinite.
Value Lifter::times_extended(Value one, Value other, int lane) {
    const auto infinity = splat_of(lane == 4 ? 0x7f800000 : 0x7ff0000000000000, lane);
    const auto sign = splat_of(lane == 4 ? static_cast<std::int64_t>(0x80000000u)
                                         : static_cast<std::int64_t>(0x8000000000000000ull),
                               lane);
    const auto two_ = splat_of(lane == 4 ? 0x40000000 : 0x4000000000000000, lane);
    const auto zero = zero_vector();
    const auto is_infinite = [&](Value value) {
        return in_lanes(Op::f_eq, in_lanes(Op::f_abs, value, lane), infinity, lane);
    };
    const auto where =
        bitwise(Op::vector_or,
                bitwise(Op::vector_and, in_lanes(Op::f_eq, one, zero, lane), is_infinite(other)),
                bitwise(Op::vector_and, is_infinite(one), in_lanes(Op::f_eq, other, zero, lane)));
    const auto instead =
        bitwise(Op::vector_or, two_,
                bitwise(Op::vector_and, bitwise(Op::vector_xor, one, other), sign));
    return build_.make(Op::bit_select, Type::v128,
                       {where, instead, in_lanes(Op::f_mul, one, other, lane)});
}

// The greater or lesser, where one that is a quiet NaN is as if it were not there. A signalling one
// gives NaN.
Value Lifter::lanes_number(Value one, Value other, int lane, bool greatest) {
    const auto plain = in_lanes(greatest ? Op::f_max : Op::f_min, one, other, lane);
    const auto quiet_bit = splat_of(lane == 4 ? 0x00400000 : 0x0008000000000000, lane);
    const auto one_is = in_lanes(Op::f_eq, one, one, lane),
               other_is = in_lanes(Op::f_eq, other, other, lane);
    const auto no_bit = [&](Value value) {
        return in_lanes(Op::lanes_eq, bitwise(Op::vector_and, value, quiet_bit), zero_vector(),
                        lane);
    };
    const auto take_other =
        bitwise(Op::vector_andnot, bitwise(Op::vector_andnot, other_is, one_is), no_bit(one));
    const auto take_one =
        bitwise(Op::vector_andnot, bitwise(Op::vector_andnot, one_is, other_is), no_bit(other));
    return build_.make(Op::bit_select, Type::v128,
                       {take_other, other,
                        build_.make(Op::bit_select, Type::v128, {take_one, one, plain})});
}

bool Lifter::vector_three(std::uint32_t word) {
    const bool q = bit(word, 30), u = bit(word, 29), scalar = bit(word, 28);
    const auto size = field(word, 23, 22), opcode = field(word, 15, 11), rd = field(word, 4, 0),
               rn = field(word, 9, 5), rm = field(word, 20, 16);
    const auto a = v(rn), b = v(rm);
    if (opcode == 3) {  // the logical ones, chosen by size
        if (scalar)
            return fail("no such instruction");
        Value out{};
        if (!u) {
            switch (size) {
                case 0:
                    out = bitwise(Op::vector_and, a, b);
                    break;
                case 1:
                    out = bitwise(Op::vector_andnot, a, b);
                    break;
                case 2:
                    out = rn == rm ? a : bitwise(Op::vector_or, a, b);
                    break;
                default:
                    out = bitwise(Op::vector_or, a, build_.make(Op::vector_not, Type::v128, {b}));
                    break;
            }
        } else {
            switch (size) {
                case 0:
                    out = bitwise(Op::vector_xor, a, b);
                    break;
                case 1:
                    out = build_.make(Op::bit_select, Type::v128, {v(rd), a, b});
                    break;  // BSL
                case 2:
                    out = build_.make(Op::bit_select, Type::v128, {b, a, v(rd)});
                    break;  // BIT
                default:
                    out = build_.make(Op::bit_select, Type::v128, {b, v(rd), a});
                    break;  // BIF
            }
        }
        finish(rd, out, q ? 16 : 8);
        return true;
    }
    if (opcode >= 24) {  // floating point: size<1> chooses, size<0> is the width
        const bool high = size & 2;
        const int lane = size & 1 ? 8 : 4;
        if (lane == 8 && !q && !scalar)
            return fail("no such instruction");
        const int keep = scalar ? lane : q ? 16 : 8;
        const auto f = [&](Op op, Value one, Value other) {
            return in_lanes(op, one, other, lane);
        };
        const auto neg = [&](Value one) { return in_lanes(Op::f_neg, one, lane); };
        const auto absolute = [&](Value one) { return in_lanes(Op::f_abs, one, lane); };
        switch (opcode) {
            case 24:  // FMAXNM, FMINNM, and the pairwise ones
                if (u) {
                    const auto [first, second] = pairs_of(a, b, lane, q);
                    finish(rd, lanes_number(first, second, lane, !high), keep);
                } else {
                    finish(rd, lanes_number(a, b, lane, !high), keep);
                }
                return true;
            case 25:
                if (u)
                    return fail("no such instruction");
                finish(rd,
                       build_.make(Op::f_fma, Type::v128, {high ? neg(a) : a, b, v(rd)}, 0,
                                   static_cast<std::uint8_t>(lane)),
                       keep);
                return true;
            case 26:
                if (!u)
                    finish(rd, f(high ? Op::f_sub : Op::f_add, a, b), keep);
                else if (!high)
                    finish(rd, pairwise(a, b, lane, Op::f_add, q), keep);
                else
                    finish(rd, absolute(f(Op::f_sub, a, b)), keep);
                return true;
            case 27:  // FMULX, FMUL
                if (high)
                    return fail("no such instruction");
                finish(rd, u ? f(Op::f_mul, a, b) : times_extended(a, b, lane), keep);
                return true;
            case 28:
                if (!u && !high)
                    finish(rd, f(Op::f_eq, a, b), keep);
                else if (u)
                    finish(rd, f(high ? Op::f_lt : Op::f_le, b, a), keep);
                else
                    return fail("no such instruction");
                return true;
            case 29:
                if (!u)
                    return fail("no such instruction");
                finish(rd, f(high ? Op::f_lt : Op::f_le, absolute(b), absolute(a)), keep);
                return true;
            case 30:
                if (!u)
                    finish(rd, f(high ? Op::f_min : Op::f_max, a, b), keep);
                else
                    finish(rd, pairwise(a, b, lane, high ? Op::f_min : Op::f_max, q), keep);
                return true;
            default:
                if (!u || high)
                    return fail("a reciprocal step that is not read");
                finish(rd, f(Op::f_div, a, b), keep);
                return true;
        }
    }
    const int lane = 1 << size;
    if (size == 3 && !q && !scalar)
        return fail("no such instruction");
    const int keep = scalar ? lane : q ? 16 : 8;
    const auto op2 = [&](Op op, Value one, Value other) { return in_lanes(op, one, other, lane); };
    const auto splat = [&](std::int64_t value) {
        return build_.make(Op::splat, Type::v128, {lane == 8 ? i64(value) : i32(value)}, 0,
                           static_cast<std::uint8_t>(lane));
    };
    const auto halve = [&](Value value, bool by_sign) {
        return build_.make(by_sign ? Op::lanes_shr_s : Op::lanes_shr_u, Type::v128, {value, i32(1)},
                           0, static_cast<std::uint8_t>(lane));
    };
    switch (opcode) {
        case 0:
            {  // SHADD, UHADD
                if (lane == 8)
                    return fail("no such instruction");
                finish(rd,
                       op2(Op::lanes_add, bitwise(Op::vector_and, a, b),
                           halve(bitwise(Op::vector_xor, a, b), !u)),
                       keep);
                return true;
            }
        case 1:
        case 5:  // SQADD, UQADD, SQSUB, UQSUB
            finish(rd, saturating(a, b, lane, opcode == 1, !u), keep);
            return true;
        case 2:
            {  // SRHADD, URHADD
                if (lane == 8)
                    return fail("no such instruction");
                if (u && lane <= 2)
                    finish(rd, op2(Op::lanes_avg_u, a, b), keep);
                else
                    finish(rd,
                           op2(Op::lanes_sub, bitwise(Op::vector_or, a, b),
                               halve(bitwise(Op::vector_xor, a, b), !u)),
                           keep);
                return true;
            }
        case 4:
            {  // SHSUB, UHSUB
                if (lane == 8)
                    return fail("no such instruction");
                const auto differ = bitwise(Op::vector_xor, a, b);
                finish(rd,
                       op2(Op::lanes_sub, halve(differ, !u), bitwise(Op::vector_and, differ, b)),
                       keep);
                return true;
            }
        case 6:
            finish(rd, op2(u ? Op::lanes_lt_u : Op::lanes_lt_s, b, a), keep);
            return true;  // CMGT, CMHI
        case 7:
            finish(rd, op2(u ? Op::lanes_le_u : Op::lanes_le_s, b, a), keep);
            return true;  // CMGE, CMHS
        case 8:
        case 9:
        case 10:
        case 11:  // SSHL, SQSHL, SRSHL, SQRSHL and the unsigned ones
            set_v(rd, shifted_by(a, b, lane, scalar ? 1 : (q ? 16 : 8) / lane, !u, opcode >= 10,
                                 opcode & 1));
            return true;
        case 12:
        case 13:  // SMAX, UMAX, SMIN, UMIN
            if (lane == 8)
                return fail("no such instruction");
            finish(rd,
                   op2(opcode == 12 ? (u ? Op::lanes_max_u : Op::lanes_max_s)
                                    : (u ? Op::lanes_min_u : Op::lanes_min_s),
                       a, b),
                   keep);
            return true;
        case 14:
        case 15:
            {  // SABD, UABD, SABA, UABA
                if (lane == 8)
                    return fail("no such instruction");
                const auto apart =
                    op2(Op::lanes_sub, op2(u ? Op::lanes_max_u : Op::lanes_max_s, a, b),
                        op2(u ? Op::lanes_min_u : Op::lanes_min_s, a, b));
                finish(rd, opcode == 14 ? apart : op2(Op::lanes_add, v(rd), apart), keep);
                return true;
            }
        case 16:
            finish(rd, op2(u ? Op::lanes_sub : Op::lanes_add, a, b), keep);
            return true;  // ADD, SUB
        case 17:          // CMTST, CMEQ
            if (u)
                finish(rd, op2(Op::lanes_eq, a, b), keep);
            else
                finish(rd,
                       build_.make(Op::vector_not, Type::v128,
                                   {op2(Op::lanes_eq, bitwise(Op::vector_and, a, b), splat(0))}),
                       keep);
            return true;
        case 18:  // MLA, MLS
            if (lane == 8)
                return fail("no such instruction");
            finish(rd, op2(u ? Op::lanes_sub : Op::lanes_add, v(rd), op2(Op::lanes_mul, a, b)),
                   keep);
            return true;
        case 19:  // MUL, PMUL
            if (lane == 8 || (u && lane != 1))
                return fail("no such instruction");
            finish(rd, u ? carryless(a, b, 1, 8) : op2(Op::lanes_mul, a, b), keep);
            return true;
        case 20:
        case 21:  // SMAXP, UMAXP, SMINP, UMINP
            if (lane == 8 || scalar)
                return fail("no such instruction");
            finish(rd,
                   pairwise(a, b, lane,
                            opcode == 20 ? (u ? Op::lanes_max_u : Op::lanes_max_s)
                                         : (u ? Op::lanes_min_u : Op::lanes_min_s),
                            q),
                   keep);
            return true;
        case 22:  // SQDMULH, SQRDMULH
            if (lane != 2 && lane != 4)
                return fail("no such instruction");
            finish(rd, doubling_high(a, b, lane, u), keep);
            return true;
        case 23:  // ADDP
            if (u || scalar)
                return fail("no such instruction");
            finish(rd, pairwise(a, b, lane, Op::lanes_add, q), keep);
            return true;
        default:
            return fail("a SIMD instruction that is not read");
    }
}

bool Lifter::vector_long(std::uint32_t word) {
    const bool q = bit(word, 30), u = bit(word, 29), scalar = bit(word, 28);
    const auto size = field(word, 23, 22), opcode = field(word, 15, 12), rd = field(word, 4, 0),
               rn = field(word, 9, 5), rm = field(word, 20, 16);
    if (scalar || size == 3)
        return fail("a long multiply that is not read");
    const int lane = 1 << size, wide_lane = lane * 2, bits = 8 * lane;
    const auto widen = [&](unsigned reg) {
        const auto op =
            q ? (u ? Op::widen_high_u : Op::widen_high_s) : (u ? Op::widen_low_u : Op::widen_low_s);
        return in_lanes(op, v(reg), wide_lane);
    };
    const auto op2 = [&](Op op, Value one, Value other) {
        return in_lanes(op, one, other, wide_lane);
    };
    switch (opcode) {
        case 0:
        case 2:
            set_v(rd, op2(opcode == 0 ? Op::lanes_add : Op::lanes_sub, widen(rn), widen(rm)));
            return true;  // ADDL, SUBL
        case 1:
        case 3:
            set_v(rd, op2(opcode == 1 ? Op::lanes_add : Op::lanes_sub, v(rn), widen(rm)));
            return true;  // ADDW, SUBW
        case 4:
        case 6:
            {  // ADDHN, SUBHN, and the rounding ones
                auto sum = op2(opcode == 4 ? Op::lanes_add : Op::lanes_sub, v(rn), v(rm));
                if (u)
                    sum = op2(Op::lanes_add, sum,
                              build_.make(Op::splat, Type::v128,
                                          {wide_lane == 8 ? i64(std::int64_t{1} << (bits - 1))
                                                          : i32(1 << (bits - 1))},
                                          0, static_cast<std::uint8_t>(wide_lane)));
                const auto down = build_.make(Op::lanes_shr_u, Type::v128, {sum, i32(bits)}, 0,
                                              static_cast<std::uint8_t>(wide_lane));
                const auto narrowed = in_lanes(Op::narrow, down, zero_vector(), wide_lane);
                if (q)
                    set_v(rd, upper_half_into(v(rd), narrowed));
                else
                    finish(rd, narrowed, 8);
                return true;
            }
        case 5:
        case 7:
            {  // ABAL, ABDL
                const auto one = widen(rn), other = widen(rm);
                const auto forward = op2(Op::lanes_sub, one, other),
                           back = op2(Op::lanes_sub, other, one);
                const auto less = op2(u ? Op::lanes_lt_u : Op::lanes_lt_s, one, other);
                const auto apart = build_.make(Op::bit_select, Type::v128, {less, back, forward});
                set_v(rd, opcode == 7 ? apart : op2(Op::lanes_add, v(rd), apart));
                return true;
            }
        case 8:
        case 10:
        case 12:
            {  // MLAL, MLSL, MULL
                const auto product = op2(Op::lanes_mul, widen(rn), widen(rm));
                set_v(rd, opcode == 12
                              ? product
                              : op2(opcode == 8 ? Op::lanes_add : Op::lanes_sub, v(rd), product));
                return true;
            }
        case 9:
        case 11:
        case 13:
            {  // SQDMLAL, SQDMLSL, SQDMULL
                if (u || lane == 1)
                    return fail("no such instruction");
                const auto product = op2(Op::lanes_mul, widen(rn), widen(rm));
                const auto doubled = saturating(product, product, wide_lane, true, true);
                set_v(rd, opcode == 13 ? doubled
                                       : saturating(v(rd), doubled, wide_lane, opcode == 9, true));
                return true;
            }
        case 14:
            {  // PMULL of bytes
                if (u || size != 0)
                    return fail("a polynomial multiply of doublewords");
                const auto unsigned_of = [&](unsigned reg) {
                    return in_lanes(q ? Op::widen_high_u : Op::widen_low_u, v(reg), 2);
                };
                set_v(rd, carryless(unsigned_of(rn), unsigned_of(rm), 2, 8));
                return true;
            }
        default:
            return fail("no such instruction");
    }
}

bool Lifter::vector_two(std::uint32_t word) {
    const bool q = bit(word, 30), u = bit(word, 29), scalar = bit(word, 28);
    const auto size = field(word, 23, 22), opcode = field(word, 16, 12), rd = field(word, 4, 0),
               rn = field(word, 9, 5);
    const bool floating = opcode >= 22 || (opcode >= 12 && opcode <= 15);
    if (floating) {
        const bool high = size & 2;
        const int lane = size & 1 ? 8 : 4;
        const int keep = scalar ? lane : q ? 16 : 8;
        const bool narrows = opcode == 22 || opcode == 23;
        if (!narrows && lane == 8 && !q && !scalar)
            return fail("no such instruction");
        const auto a = v(rn);
        const auto zero = [&] { return zero_vector(); };
        const auto f = [&](Op op, Value one, Value other) {
            return in_lanes(op, one, other, lane);
        };
        const auto rounded = [&](Op op, Value value) { return in_lanes(op, value, lane); };
        const auto away = [&](Value value) {  // to the nearest, ties away from zero
            const auto whole = in_lanes(Op::f_trunc, value, lane);
            const auto part = in_lanes(Op::f_abs, f(Op::f_sub, value, whole), lane);
            const auto half = build_.make(Op::splat, Type::v128,
                                          {lane == 4 ? i32(0x3f000000) : i64(0x3fe0000000000000)},
                                          0, static_cast<std::uint8_t>(lane));
            const auto one = build_.make(Op::splat, Type::v128,
                                         {lane == 4 ? i32(0x3f800000) : i64(0x3ff0000000000000)}, 0,
                                         static_cast<std::uint8_t>(lane));
            const auto minus = in_lanes(Op::f_neg, one, lane);
            const auto toward =
                build_.make(Op::bit_select, Type::v128, {f(Op::f_lt, value, zero()), minus, one});
            // Where there is nothing to add the whole part is kept as it is, so that -0 stays -0.
            return build_.make(Op::bit_select, Type::v128,
                               {f(Op::f_le, half, part), f(Op::f_add, whole, toward), whole});
        };
        const auto to_integer = [&](Value value) {
            finish(rd, in_lanes(u ? Op::truncate_u : Op::truncate_s, value, lane), keep);
        };
        switch (opcode) {
            case 12:
                if (!high)
                    return fail("no such instruction");
                finish(rd, u ? f(Op::f_le, zero(), a) : f(Op::f_lt, zero(), a), keep);
                return true;
            case 13:
                if (!high)
                    return fail("no such instruction");
                finish(rd, u ? f(Op::f_le, a, zero()) : f(Op::f_eq, a, zero()), keep);
                return true;
            case 14:
                if (!high || u)
                    return fail("no such instruction");
                finish(rd, f(Op::f_lt, a, zero()), keep);
                return true;
            case 15:
                if (!high)
                    return fail("no such instruction");
                finish(rd, rounded(u ? Op::f_neg : Op::f_abs, a), keep);
                return true;
            case 22:
                {  // FCVTN, FCVTXN: two doubles to two singles
                    if (high || (!(size & 1) && (u || scalar)))
                        return fail("no such instruction");
                    Value out = zero_vector();
                    if (!(size & 1)) {  // FCVTN: four singles to four halves
                        for (int i = 0; i < 4; ++i)
                            out = with_lane(out, i, 2,
                                            to_half(build_.make(Op::bitcast, Type::f32,
                                                                {lane_of(a, i, 4)})));
                        if (q)
                            set_v(rd, upper_half_into(v(rd), out));
                        else
                            finish(rd, out, 8);
                        return true;
                    }
                    if (!u && !scalar) {
                        out = build_.make(Op::f_demote, Type::v128, {a}, 0, 4);
                    } else {
                        for (int i = 0; i < (scalar ? 1 : 2); ++i) {
                            const auto value =
                                build_.make(Op::bitcast, Type::f64, {lane_of(a, i, 8)});
                            const auto bits_made =
                                u ? to_odd(value)
                                  : build_.make(Op::bitcast, Type::i32,
                                                {build_.make(Op::f_demote, Type::f32, {value})});
                            out = with_lane(out, i, 4, bits_made);
                        }
                    }
                    if (q && !scalar)
                        set_v(rd, upper_half_into(v(rd), out));
                    else
                        finish(rd, out, 8);
                    return true;
                }
            case 23:
                {  // FCVTL: two singles to two doubles
                    if (u || high)
                        return fail("no such instruction");
                    if (!(size & 1)) {  // four halves to four singles
                        Value out = zero_vector();
                        for (int i = 0; i < 4; ++i)
                            out = with_lane(out, i, 4,
                                            build_.make(Op::bitcast, Type::i32,
                                                        {from_half(lane_of(a, q ? i + 4 : i, 2))}));
                        set_v(rd, out);
                        return true;
                    }
                    const auto from = q ? build_.shuffle(a, a,
                                                         {8, 9, 10, 11, 12, 13, 14, 15, 8, 9, 10,
                                                          11, 12, 13, 14, 15})
                                        : a;
                    set_v(rd, build_.make(Op::f_promote, Type::v128, {from}, 0, 8));
                    return true;
                }
            case 24:  // FRINTN, FRINTA, FRINTP
                if (!high)
                    finish(rd, u ? away(a) : rounded(Op::f_nearest, a), keep);
                else if (!u)
                    finish(rd, rounded(Op::f_ceil, a), keep);
                else
                    return fail("no such instruction");
                return true;
            case 25:  // FRINTM, FRINTX, FRINTZ, FRINTI
                if (!high)
                    finish(rd, rounded(u ? Op::f_nearest : Op::f_floor, a), keep);
                else
                    finish(rd, rounded(u ? Op::f_nearest : Op::f_trunc, a), keep);
                return true;
            case 26:
                to_integer(rounded(high ? Op::f_ceil : Op::f_nearest, a));
                return true;  // FCVTNS, FCVTPS
            case 27:
                to_integer(high ? a : rounded(Op::f_floor, a));
                return true;  // FCVTMS, FCVTZS
            case 28:
                if (high)
                    return fail("an estimate that is not read");
                to_integer(away(a));  // FCVTAS
                return true;
            case 29:
                if (high)
                    return fail("an estimate that is not read");
                finish(rd, in_lanes(u ? Op::convert_u : Op::convert_s, a, lane),
                       keep);  // SCVTF, UCVTF
                return true;
            case 31:
                if (!high || !u)
                    return fail("no such instruction");
                finish(rd, rounded(Op::f_sqrt, a), keep);
                return true;
            default:
                return fail("no such instruction");
        }
    }
    const int lane = 1 << size, bits = 8 * lane;
    const bool narrows = opcode == 18 || opcode == 20;
    if (size == 3 && !q && !scalar && !narrows)
        return fail("no such instruction");
    const int keep = scalar ? lane : q ? 16 : 8;
    const auto a = v(rn);
    const auto zero = [&] { return zero_vector(); };
    const auto splat = [&](std::int64_t value, int width_lane) {
        return build_.make(Op::splat, Type::v128, {width_lane == 8 ? i64(value) : i32(value)}, 0,
                           static_cast<std::uint8_t>(width_lane));
    };
    const auto reverse = [&](int container) {
        std::array<std::uint8_t, 16> names{};
        for (int i = 0; i < 16; ++i) {
            const int start = i / container * container, element = (i - start) / lane;
            names[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(
                start + (container / lane - 1 - element) * lane + (i - start) % lane);
        }
        finish(rd, build_.shuffle(a, a, names), keep);
    };
    switch (opcode) {
        case 0:  // REV64, REV32
            if (size >= (u ? 2u : 3u))
                return fail("no such instruction");
            reverse(u ? 4 : 8);
            return true;
        case 1:  // REV16
            if (size != 0 || u)
                return fail("no such instruction");
            reverse(2);
            return true;
        case 2:
        case 6:
            {  // SADDLP, UADDLP, SADALP, UADALP
                if (size == 3)
                    return fail("no such instruction");
                const int wide_lane = lane * 2;
                const auto shift = [&](Value value, Op op) {
                    return build_.make(op, Type::v128, {value, i32(bits)}, 0,
                                       static_cast<std::uint8_t>(wide_lane));
                };
                const auto high = shift(a, u ? Op::lanes_shr_u : Op::lanes_shr_s);
                const auto low =
                    shift(shift(a, Op::lanes_shl), u ? Op::lanes_shr_u : Op::lanes_shr_s);
                auto sum = in_lanes(Op::lanes_add, low, high, wide_lane);
                if (opcode == 6)
                    sum = in_lanes(Op::lanes_add, v(rd), sum, wide_lane);
                finish(rd, sum, q ? 16 : 8);
                return true;
            }
        case 4:
            {  // CLS, CLZ: each lane for itself
                if (size == 3)
                    return fail("no such instruction");
                Value out = zero_vector();
                for (int i = 0; i < (q ? 16 : 8) / lane; ++i) {
                    auto value = lane_of(a, i, lane, !u);
                    if (u)
                        out = with_lane(out, i, lane,
                                        two(Op::sub, one_of(Op::clz, value), i32(32 - bits)));
                    else {
                        const auto differ = two(Op::bit_xor, value, two(Op::shr_s, value, i32(31)));
                        out = with_lane(out, i, lane,
                                        two(Op::sub, one_of(Op::clz, differ), i32(33 - bits)));
                    }
                }
                set_v(rd, out);
                return true;
            }
        case 5:  // CNT, NOT, RBIT
            if (!u && size == 0)
                finish(rd, in_lanes(Op::lanes_popcount, a, 1), keep);
            else if (u && size == 0)
                finish(rd, build_.make(Op::vector_not, Type::v128, {a}), keep);
            else if (u && size == 1) {  // the bits of every byte, by halves of it looked up
                std::array<std::uint8_t, 16> turned{0, 8, 4, 12, 2, 10, 6, 14,
                                                    1, 9, 5, 13, 3, 11, 7, 15};
                const auto table = build_.vector(turned);
                const auto low = bitwise(Op::pick, table, bitwise(Op::vector_and, a, splat(15, 1)));
                const auto high =
                    bitwise(Op::pick, table,
                            build_.make(Op::lanes_shr_u, Type::v128, {a, i32(4)}, 0, 1));
                finish(rd,
                       bitwise(Op::vector_or,
                               build_.make(Op::lanes_shl, Type::v128, {low, i32(4)}, 0, 1), high),
                       keep);
            } else {
                return fail("no such instruction");
            }
            return true;
        case 7:
            {  // SQABS, SQNEG: the least value has no positive one, and gives the greatest
                const auto made = in_lanes(u ? Op::lanes_neg : Op::lanes_abs, a, lane);
                const auto least =
                    splat_of(lane == 8 ? static_cast<std::int64_t>(0x8000000000000000ull)
                                       : std::int64_t{1} << (bits - 1),
                             lane);
                finish(rd,
                       in_lanes(Op::lanes_add, made, in_lanes(Op::lanes_eq, a, least, lane), lane),
                       keep);
                return true;
            }
        case 8:
            finish(rd, in_lanes(u ? Op::lanes_le_s : Op::lanes_lt_s, zero(), a, lane), keep);
            return true;  // CMGT, CMGE #0
        case 9:           // CMEQ, CMLE #0
            if (u)
                finish(rd, in_lanes(Op::lanes_le_s, a, zero(), lane), keep);
            else
                finish(rd, in_lanes(Op::lanes_eq, a, zero(), lane), keep);
            return true;
        case 10:  // CMLT #0
            if (u)
                return fail("no such instruction");
            finish(rd, in_lanes(Op::lanes_lt_s, a, zero(), lane), keep);
            return true;
        case 11:
            finish(rd, in_lanes(u ? Op::lanes_neg : Op::lanes_abs, a, lane), keep);
            return true;  // ABS, NEG
        case 18:
        case 20:
            {  // XTN, SQXTUN, SQXTN, UQXTN
                if (size == 3)
                    return fail("no such instruction");
                const int wide_lane = lane * 2;
                Value source = a;
                Op narrowing = Op::narrow;
                if (opcode == 18 && u)
                    narrowing = Op::narrow_u;
                else if (opcode == 20 && !u)
                    narrowing = Op::narrow_s;
                else if (opcode == 20) {
                    const auto most =
                        splat(wide_lane == 8 ? 0xffff'ffffll : (1ll << bits) - 1, wide_lane);
                    if (wide_lane == 8)
                        source = build_.make(Op::bit_select, Type::v128,
                                             {in_lanes(Op::lanes_lt_u, a, most, 8), a, most});
                    else
                        source = in_lanes(Op::lanes_min_u, a, most, wide_lane);
                }
                const auto narrowed = in_lanes(narrowing, source, zero(), wide_lane);
                if (scalar)
                    finish(rd, narrowed, lane);
                else if (q)
                    set_v(rd, upper_half_into(v(rd), narrowed));
                else
                    finish(rd, narrowed, 8);
                return true;
            }
        case 19:
            {  // SHLL
                if (!u || size == 3)
                    return fail("no such instruction");
                const auto widened = in_lanes(q ? Op::widen_high_u : Op::widen_low_u, a, lane * 2);
                set_v(rd, build_.make(Op::lanes_shl, Type::v128, {widened, i32(bits)}, 0,
                                      static_cast<std::uint8_t>(lane * 2)));
                return true;
            }
        default:
            return fail("a saturating SIMD instruction that is not read");
    }
}

bool Lifter::vector_across(std::uint32_t word) {
    const bool q = bit(word, 30), u = bit(word, 29), scalar = bit(word, 28);
    const auto size = field(word, 23, 22), opcode = field(word, 16, 12), rd = field(word, 4, 0),
               rn = field(word, 9, 5);
    const auto a = v(rn);
    if (scalar) {  // the pairwise ones: ADDP of two doublewords, FADDP and the like of two floats
        if (!u && opcode == 27 && size == 3) {
            set_scalar(rd, add(lane_of(a, 0, 8), lane_of(a, 1, 8)));
            return true;
        }
        if (!u)
            return fail("no such instruction");
        const int lane = size & 1 ? 8 : 4;
        const bool high = size & 2;
        const auto type = lane == 4 ? Type::f32 : Type::f64;
        const auto part = [&](int i) {
            return build_.make(Op::bitcast, type, {lane_of(a, i, lane)});
        };
        if (opcode == 12) {  // FMAXNMP, FMINNMP
            set_scalar(rd, scalar_number(part(0), part(1), !high));
            return true;
        }
        Op op{};
        if (opcode == 13 && !high)
            op = Op::f_add;
        else if (opcode == 15)
            op = high ? Op::f_min : Op::f_max;
        else
            return fail("no such instruction");
        set_scalar(rd, build_.make(op, type, {part(0), part(1)}));
        return true;
    }
    if (opcode == 12 || opcode == 15) {  // FMAXNMV, FMINNMV, FMAXV, FMINV of four singles
        if (!u || !q || (size & 1))
            return fail("no such instruction");
        const bool least = size & 2;
        const auto part = [&](int i) {
            return build_.make(Op::bitcast, Type::f32, {lane_of(a, i, 4)});
        };
        const auto pair = [&](Value one, Value other) {
            if (opcode == 12)
                return scalar_number(one, other, !least);
            return build_.make(least ? Op::f_min : Op::f_max, Type::f32, {one, other});
        };
        const auto low = pair(part(0), part(1)), high = pair(part(2), part(3));
        set_scalar(rd, pair(low, high));
        return true;
    }
    const int lane = 1 << size;
    if (size == 3 || (size == 2 && !q))
        return fail("no such instruction");
    const int count = (q ? 16 : 8) / lane;
    if (opcode == 3) {  // SADDLV, UADDLV
        const auto type = lane == 4 ? Type::i64 : Type::i32;
        const auto part = [&](int i) {
            auto value = lane_of(a, i, lane, !u && lane < 4);
            if (type == Type::i64)
                value = extend(value, !u, 32, Type::i64);
            return value;
        };
        Value sum = part(0);
        for (int i = 1; i < count; ++i)
            sum = add(sum, part(i));
        if (lane == 1)
            sum = extend(sum, false, 16, Type::i32);
        set_scalar(rd, sum);
        return true;
    }
    Op op{};
    if (opcode == 27 && !u)
        op = Op::lanes_add;
    else if (opcode == 10)
        op = u ? Op::lanes_max_u : Op::lanes_max_s;
    else if (opcode == 26)
        op = u ? Op::lanes_min_u : Op::lanes_min_s;
    else
        return fail("an instruction across lanes that is not read");
    // Halves brought together until one lane holds them all.
    Value out = q ? a : build_.make(Op::vector_and, Type::v128, {a, low_half()});
    for (int width_bytes = (q ? 8 : 4); width_bytes >= lane; width_bytes /= 2) {
        std::array<std::uint8_t, 16> names{};
        names.fill(32);
        for (int i = 0; i < width_bytes; ++i)
            names[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(width_bytes + i);
        // The other lanes keep themselves where the pair has none, so that a least or most is not
        // taken with 0.
        for (int i = width_bytes; i < 16; ++i)
            names[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(i);
        out = in_lanes(op, out, build_.shuffle(out, out, names), lane);
    }
    finish(rd, out, lane);
    return true;
}

bool Lifter::vector_element(std::uint32_t word) {
    const bool q = bit(word, 30), u = bit(word, 29), scalar = bit(word, 28);
    const auto size = field(word, 23, 22), opcode = field(word, 15, 12), rd = field(word, 4, 0),
               rn = field(word, 9, 5);
    const bool l = bit(word, 21), m = bit(word, 20), h = bit(word, 11);
    const bool floating = opcode == 1 || opcode == 5 || opcode == 9;
    int lane = 0, index = 0;
    unsigned rm = field(word, 19, 16);
    if (opcode == 14 && !scalar) {  // SDOT, UDOT with one group of four bytes of the other
        if (size != 2)
            return fail("no such instruction");
        const auto group = spread(v(field(word, 20, 16)), h << 1 | l, 4);
        finish(rd, in_lanes(Op::lanes_add, v(rd), dot(v(rn), group, !u), 4), q ? 16 : 8);
        return true;
    }
    if (floating) {
        if (size < 2)
            return fail("X: an instruction of half precision");
        lane = size == 2 ? 4 : 8;
        rm |= m << 4;
        if (size == 2)
            index = h << 1 | l;
        else {
            if (l)
                return fail("no such instruction");
            index = h;
        }
    } else {
        if (size == 1)
            lane = 2, index = h << 2 | l << 1 | m;
        else if (size == 2)
            lane = 4, index = h << 1 | l, rm |= m << 4;
        else
            return fail("no such instruction");
    }
    const auto element = spread(v(rm), index, lane);
    const auto a = v(rn);
    if (floating) {
        if (lane == 8 && !q && !scalar)
            return fail("no such instruction");
        const int keep = scalar ? lane : q ? 16 : 8;
        if (opcode == 9) {
            finish(rd, u ? times_extended(a, element, lane) : in_lanes(Op::f_mul, a, element, lane),
                   keep);
        } else {
            if (u)
                return fail("no such instruction");
            const auto first = opcode == 5 ? in_lanes(Op::f_neg, a, lane) : a;
            finish(rd,
                   build_.make(Op::f_fma, Type::v128, {first, element, v(rd)}, 0,
                               static_cast<std::uint8_t>(lane)),
                   keep);
        }
        return true;
    }
    if ((opcode == 12 || opcode == 13) && !u) {  // SQDMULH, SQRDMULH
        finish(rd, doubling_high(a, element, lane, opcode == 13), scalar ? lane : q ? 16 : 8);
        return true;
    }
    if (scalar)
        return fail("a saturating multiply that is not read");
    const int keep = q ? 16 : 8;
    if ((opcode == 3 || opcode == 7 || opcode == 11) && !u) {  // SQDMLAL, SQDMLSL, SQDMULL
        const auto wide_lane = lane * 2;
        const auto one = in_lanes(q ? Op::widen_high_s : Op::widen_low_s, a, wide_lane);
        const auto product =
            in_lanes(Op::lanes_mul, one, in_lanes(Op::widen_low_s, element, wide_lane), wide_lane);
        const auto doubled = saturating(product, product, wide_lane, true, true);
        set_v(rd,
              opcode == 11 ? doubled : saturating(v(rd), doubled, wide_lane, opcode == 3, true));
        return true;
    }
    if ((opcode == 8 && !u) || (opcode == 0 && u) || (opcode == 4 && u)) {  // MUL, MLA, MLS
        const auto product = in_lanes(Op::lanes_mul, a, element, lane);
        if (opcode == 8)
            finish(rd, product, keep);
        else
            finish(rd, in_lanes(opcode == 0 ? Op::lanes_add : Op::lanes_sub, v(rd), product, lane),
                   keep);
        return true;
    }
    if (opcode == 10 || opcode == 2 || opcode == 6) {  // MULL, MLAL, MLSL
        const auto op =
            q ? (u ? Op::widen_high_u : Op::widen_high_s) : (u ? Op::widen_low_u : Op::widen_low_s);
        const auto wide_lane = lane * 2;
        const auto other = in_lanes(u ? Op::widen_low_u : Op::widen_low_s, element, wide_lane);
        const auto product = in_lanes(Op::lanes_mul, in_lanes(op, a, wide_lane), other, wide_lane);
        if (opcode == 10)
            set_v(rd, product);
        else
            set_v(rd,
                  in_lanes(opcode == 2 ? Op::lanes_add : Op::lanes_sub, v(rd), product, wide_lane));
        return true;
    }
    return fail("an instruction on an element that is not read");
}

}  // namespace okbc::aarch64
