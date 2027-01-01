// The instructions of cryptography: the rounds of AES, of SHA-1, SHA-256 and SHA-512, the
// operations of SHA-3, and the product without carries of two doublewords.
module okbc.aarch64;

import std;
import okbc.ir;
import :lifter;

namespace okbc::aarch64 {

namespace {

// The state of AES holds its four columns one after another. ShiftRows turns row r by r columns;
// `back` the other way.
constexpr std::array<std::uint8_t, 16> rows(bool back) {
    std::array<std::uint8_t, 16> names{};
    for (int column = 0; column < 4; ++column)
        for (int row = 0; row < 4; ++row)
            names[static_cast<std::size_t>(4 * column + row)] =
                static_cast<std::uint8_t>(4 * ((column + (back ? 4 - row : row)) % 4) + row);
    return names;
}
// Each column turned by `by` of its bytes.
constexpr std::array<std::uint8_t, 16> turned(int by) {
    std::array<std::uint8_t, 16> names{};
    for (int i = 0; i < 16; ++i)
        names[static_cast<std::size_t>(i)] =
            static_cast<std::uint8_t>(i / 4 * 4 + (i % 4 + by) % 4);
    return names;
}

}  // namespace

std::optional<bool> Lifter::crypto(std::uint32_t word) {
    const auto rd = field(word, 4, 0), rn = field(word, 9, 5), rm = field(word, 20, 16),
               ra = field(word, 14, 10);
    const auto words_of = [&](Value of) {
        return std::array{lane_of(of, 0, 4), lane_of(of, 1, 4), lane_of(of, 2, 4),
                          lane_of(of, 3, 4)};
    };
    const auto doubles_of = [&](Value of) {
        return std::array{lane_of(of, 0, 8), lane_of(of, 1, 8)};
    };
    const auto from_words = [&](const std::array<Value, 4>& lanes) {
        auto made = zero_vector();
        for (int i = 0; i < 4; ++i)
            made = with_lane(made, i, 4, lanes[static_cast<std::size_t>(i)]);
        return made;
    };
    const auto from_doubles = [&](Value low, Value high) {
        return with_lane(with_lane(zero_vector(), 0, 8, low), 1, 8, high);
    };
    const auto x_or = [&](Value one, Value other) { return two(Op::bit_xor, one, other); };
    const auto and_ = [&](Value one, Value other) { return two(Op::bit_and, one, other); };
    // The exclusive or of a value turned right by three amounts, or shifted by the third.
    const auto sigma = [&](Value value, int a, int b, int c, bool shifts = false) {
        const bool doubles = build_.type_of(value) == Type::i64;
        const auto last =
            shifts ? two(Op::shr_u, value, wide_constant(doubles, c)) : rotated(value, c);
        return x_or(x_or(rotated(value, a), rotated(value, b)), last);
    };
    const auto choose = [&](Value on, Value one, Value other) {
        return x_or(and_(x_or(one, other), on), other);
    };
    const auto majority = [&](Value a, Value b, Value c) {
        return two(Op::bit_or, and_(a, b), and_(two(Op::bit_or, a, b), c));
    };

    if ((word & 0xffffcc00) == 0x4e284800) {  // AESE, AESD, AESMC, AESIMC
        const auto xtime = [&](Value value) {
            const auto doubled = lanes_by(Op::lanes_shl, value, 1, 1);
            return bitwise(Op::vector_xor, doubled,
                           bitwise(Op::vector_and,
                                   in_lanes(Op::lanes_lt_s, value, zero_vector(), 1),
                                   splat_of(0x1b, 1)));
        };
        const auto turn = [&](Value value, int by) {
            return build_.shuffle(value, value, turned(by));
        };
        // MixColumns: 2a ⊕ 3b ⊕ c ⊕ d of each byte and the three after it in its column.
        const auto mix = [&](Value a) {
            const auto b = turn(a, 1);
            const auto rest =
                bitwise(Op::vector_xor, b, bitwise(Op::vector_xor, turn(a, 2), turn(a, 3)));
            return bitwise(Op::vector_xor, xtime(bitwise(Op::vector_xor, a, b)), rest);
        };
        switch (field(word, 13, 12)) {
            case 0:
            case 1:
                {
                    const bool back = field(word, 13, 12) == 1;
                    const auto state = bitwise(Op::vector_xor, v(rd), v(rn));
                    const auto boxed =
                        build_.make(back ? Op::aes_unsub : Op::aes_sub, Type::v128, {state});
                    set_v(rd, build_.shuffle(boxed, boxed, rows(back)));
                    return true;
                }
            case 2:
                set_v(rd, mix(v(rn)));
                return true;
            default:
                {  // the inverse is MixColumns of each byte with four times its sum with the one
                   // across
                    const auto a = v(rn);
                    const auto across = bitwise(Op::vector_xor, a, turn(a, 2));
                    set_v(rd, mix(bitwise(Op::vector_xor, a, xtime(xtime(across)))));
                    return true;
                }
        }
    }
    if ((word & 0xbfe0fc00) == 0x0ee0e000) {  // PMULL, PMULL2 of doublewords
        const int half = bit(word, 30) ? 1 : 0;
        set_v(rd, build_.make(Op::carryless, Type::v128,
                              {lane_of(v(rn), half, 8), lane_of(v(rm), half, 8)}));
        return true;
    }
    if ((word & 0xffe08c00) == 0x5e000000) {
        const auto opcode = field(word, 14, 12);
        if (opcode <= 2) {  // SHA1C, SHA1P, SHA1M: four rounds
            auto x = words_of(v(rd));
            auto y = lane_of(v(rn), 0, 4);
            const auto w = words_of(v(rm));
            for (std::size_t e = 0; e < 4; ++e) {
                const auto f = opcode == 0   ? choose(x[1], x[2], x[3])
                               : opcode == 1 ? x_or(x_or(x[1], x[2]), x[3])
                                             : majority(x[1], x[2], x[3]);
                const auto t = add(add(add(y, rotated(x[0], 27)), f), w[e]);
                const auto last = x[3];
                x = {t, x[0], rotated(x[1], 2), x[2]};
                y = last;
            }
            set_v(rd, from_words(x));
            return true;
        }
        if (opcode == 3) {  // SHA1SU0
            std::array<std::uint8_t, 16> names{};
            for (std::uint8_t i = 0; i < 16; ++i)
                names[i] = static_cast<std::uint8_t>(i < 8 ? 8 + i : 16 + i - 8);
            const auto shifted = build_.shuffle(v(rd), v(rn), names);
            set_v(rd, bitwise(Op::vector_xor, bitwise(Op::vector_xor, shifted, v(rd)), v(rm)));
            return true;
        }
        if (opcode == 4 ||
            opcode == 5) {  // SHA256H, SHA256H2: four rounds, of which one gives x and the other y
            const bool first = opcode == 4;
            auto x = words_of(v(first ? rd : rn));
            auto y = words_of(v(first ? rn : rd));
            const auto w = words_of(v(rm));
            for (std::size_t e = 0; e < 4; ++e) {
                const auto t =
                    add(add(add(y[3], sigma(y[0], 6, 11, 25)), choose(y[0], y[1], y[2])), w[e]);
                const auto high = add(x[3], t);
                const auto low = add(add(t, sigma(x[0], 2, 13, 22)), majority(x[0], x[1], x[2]));
                x = {low, x[0], x[1], x[2]};
                y = {high, y[0], y[1], y[2]};
            }
            set_v(rd, from_words(first ? x : y));
            return true;
        }
        if (opcode == 6) {  // SHA256SU1
            const auto d = words_of(v(rd)), n = words_of(v(rn)), m = words_of(v(rm));
            const std::array t0{n[1], n[2], n[3], m[0]};
            std::array<Value, 4> made{};
            const auto small = [&](Value value) { return sigma(value, 17, 19, 10, true); };
            made[0] = add(add(small(m[2]), d[0]), t0[0]);
            made[1] = add(add(small(m[3]), d[1]), t0[1]);
            made[2] = add(add(small(made[0]), d[2]), t0[2]);
            made[3] = add(add(small(made[1]), d[3]), t0[3]);
            set_v(rd, from_words(made));
            return true;
        }
        return fail("no such instruction");
    }
    if ((word & 0xffffcc00) == 0x5e280800) {
        switch (field(word, 13, 12)) {
            case 0:
                set_scalar(rd, rotated(lane_of(v(rn), 0, 4), 2));
                return true;  // SHA1H
            case 1:
                {  // SHA1SU1
                    const auto d = words_of(v(rd)), n = words_of(v(rn));
                    const std::array t{x_or(d[0], n[1]), x_or(d[1], n[2]), x_or(d[2], n[3]), d[3]};
                    set_v(rd, from_words({rotated(t[0], 31), rotated(t[1], 31), rotated(t[2], 31),
                                          x_or(rotated(t[3], 31), rotated(t[0], 30))}));
                    return true;
                }
            case 2:
                {  // SHA256SU0
                    const auto d = words_of(v(rd)), n = words_of(v(rn));
                    const std::array t{d[1], d[2], d[3], n[0]};
                    std::array<Value, 4> made{};
                    for (std::size_t e = 0; e < 4; ++e)
                        made[e] = add(sigma(t[e], 7, 18, 3, true), d[e]);
                    set_v(rd, from_words(made));
                    return true;
                }
            default:
                return fail("no such instruction");
        }
    }
    if ((word & 0xffe0f000) == 0xce608000) {
        const auto opcode = field(word, 11, 10);
        const auto n = doubles_of(v(rn)), m = doubles_of(v(rm));
        if (opcode == 3) {  // RAX1
            const auto other = v(rm);
            const auto once = bitwise(Op::vector_or, lanes_by(Op::lanes_shl, other, 1, 8),
                                      lanes_by(Op::lanes_shr_u, other, 63, 8));
            set_v(rd, bitwise(Op::vector_xor, v(rn), once));
            return true;
        }
        const auto d = doubles_of(v(rd));
        Value low{}, high{};
        if (opcode == 0) {  // SHA512H
            const auto big = [&](Value value) { return sigma(value, 14, 18, 41); };
            high = add(add(choose(m[1], n[0], n[1]), big(m[1])), d[1]);
            const auto sum = add(high, m[0]);
            low = add(add(choose(sum, m[1], n[0]), big(sum)), d[0]);
        } else if (opcode == 1) {  // SHA512H2
            const auto big = [&](Value value) { return sigma(value, 28, 34, 39); };
            high = add(add(majority(n[0], m[1], m[0]), big(m[0])), d[1]);
            low = add(add(majority(high, m[0], m[1]), big(high)), d[0]);
        } else {  // SHA512SU1
            const auto small = [&](Value value) { return sigma(value, 19, 61, 6, true); };
            high = add(add(d[1], small(n[1])), m[1]);
            low = add(add(d[0], small(n[0])), m[0]);
        }
        set_v(rd, from_doubles(low, high));
        return true;
    }
    if ((word & 0xfffffc00) == 0xcec08000) {  // SHA512SU0
        const auto d = doubles_of(v(rd)), n = doubles_of(v(rn));
        const auto small = [&](Value value) { return sigma(value, 1, 8, 7, true); };
        set_v(rd, from_doubles(add(d[0], small(d[1])), add(d[1], small(n[0]))));
        return true;
    }
    if ((word & 0xffe08000) == 0xce408000 || (word & 0xffe0f800) == 0xce60c000)
        return fail("X: an instruction of SM3");
    if ((word & 0xfffffc00) == 0xcec08400 || (word & 0xffe0fc00) == 0xce60c800)
        return fail("X: an instruction of SM4");
    if ((word & 0xffc08000) == 0xce000000) {  // EOR3, BCAX
        if (field(word, 22, 21) > 1)
            return fail("X: an instruction of SM3");
        const auto other = bit(word, 21) ? bitwise(Op::vector_andnot, v(rm), v(ra))
                                         : bitwise(Op::vector_xor, v(rm), v(ra));
        set_v(rd, bitwise(Op::vector_xor, v(rn), other));
        return true;
    }
    if ((word & 0xffe00000) == 0xce800000) {  // XAR
        const int by = static_cast<int>(field(word, 15, 10));
        const auto both = bitwise(Op::vector_xor, v(rn), v(rm));
        set_v(rd, by ? bitwise(Op::vector_or, lanes_by(Op::lanes_shr_u, both, by, 8),
                               lanes_by(Op::lanes_shl, both, 64 - by, 8))
                     : both);
        return true;
    }
    return std::nullopt;
}

}  // namespace okbc::aarch64
