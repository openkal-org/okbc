// The meaning of okir, as a program: one operation after another, over memory that is an array of
// bytes. What a pure operation gives is `evaluate`, which the passes that work values out ahead
// call too.
module okbc.ir;

import std;

namespace okbc::ir {

namespace {

constexpr Bits cut(Bits value, int bits) {
    return bits >= 64 ? value : value & ((Bits{1} << bits) - 1);
}
constexpr std::int64_t signed_of(Bits value, int bits) {
    const auto up = 64 - bits;
    return static_cast<std::int64_t>(value << up) >> up;
}

struct Wide {
    Bits high, low;
};
constexpr Wide product(Bits one, Bits other) {
    const Bits a = one >> 32, b = cut(one, 32), c = other >> 32, d = cut(other, 32);
    const Bits low = b * d, middle = a * d + (low >> 32), across = b * c + cut(middle, 32);
    return {a * c + (middle >> 32) + (across >> 32), across << 32 | cut(low, 32)};
}

// Two integers of `bits` bits, one. Defined for every pair: a division by 0 is 0 and the smallest
// by -1 is itself, a shift is by its amount modulo the width.
constexpr Bits two(Op op, Bits one, Bits other, int bits) {
    const auto by = static_cast<int>(other & static_cast<Bits>(bits - 1));
    const auto s1 = signed_of(one, bits), s2 = signed_of(other, bits);
    Bits out = 0;
    switch (op) {
        case Op::add:
            out = one + other;
            break;
        case Op::sub:
            out = one - other;
            break;
        case Op::mul:
            out = one * other;
            break;
        case Op::mul_high_u:
            out = bits == 64 ? product(one, other).high : one * other >> 32;
            break;
        case Op::mul_high_s:
            if (bits == 32)
                out = static_cast<Bits>(s1 * s2 >> 32);
            else
                out = product(one, other).high - (s1 < 0 ? other : 0) - (s2 < 0 ? one : 0);
            break;
        case Op::div_u:
            out = other ? one / other : 0;
            break;
        case Op::div_s:
            out = !s2 ? 0 : s2 == -1 ? 0 - one : static_cast<Bits>(s1 / s2);
            break;
        case Op::bit_and:
            out = one & other;
            break;
        case Op::bit_or:
            out = one | other;
            break;
        case Op::bit_xor:
            out = one ^ other;
            break;
        case Op::shl:
            out = one << by;
            break;
        case Op::shr_u:
            out = one >> by;
            break;
        case Op::shr_s:
            out = static_cast<Bits>(s1 >> by);
            break;
        case Op::rotr:
            out = by ? one >> by | one << (bits - by) : one;
            break;
        default:
            break;
    }
    return cut(out, bits);
}

constexpr bool holds(Op op, Bits one, Bits other, int bits) {
    const auto s1 = signed_of(one, bits), s2 = signed_of(other, bits);
    const auto sum = cut(one + other, bits), rest = cut(one - other, bits);
    const auto top = [bits](Bits value) { return value >> (bits - 1) & 1; };
    switch (op) {
        case Op::eq:
            return one == other;
        case Op::ne:
            return one != other;
        case Op::lt_s:
            return s1 < s2;
        case Op::lt_u:
            return one < other;
        case Op::le_s:
            return s1 <= s2;
        case Op::le_u:
            return one <= other;
        case Op::carry_add:
            return sum < one;
        case Op::overflow_add:
            return top(~(one ^ other) & (one ^ sum));
        case Op::overflow_sub:
            return top((one ^ other) & (one ^ rest));
        default:
            return false;
    }
}

using Bytes = std::array<std::uint8_t, 16>;
Bytes bytes_of(const Word& word) {
    return std::bit_cast<Bytes>(std::array{word.low, word.high});
}
Word word_of(const Bytes& bytes) {
    const auto halves = std::bit_cast<std::array<Bits, 2>>(bytes);
    return {halves[0], halves[1]};
}

Bits lane_at(const Bytes& from, int index, int width) {
    Bits out = 0;
    std::memcpy(&out, from.data() + index * width, static_cast<std::size_t>(width));
    return out;
}
void set_lane(Bytes& to, int index, int width, Bits value) {
    std::memcpy(to.data() + index * width, &value, static_cast<std::size_t>(width));
}

template <class Float>
using Same = std::conditional_t<sizeof(Float) == 4, std::uint32_t, std::uint64_t>;

template <class Float>
Float float_of(Bits bits) {
    return std::bit_cast<Float>(static_cast<Same<Float>>(bits));
}
template <class Float>
Bits bits_of(Float value) {
    return std::bit_cast<Same<Float>>(value);
}

// IEEE 754-2019 minimum and maximum: a NaN gives a NaN, and -0 is below +0.
template <class Float>
Float lesser(Float one, Float other, bool least) {
    if (std::isnan(one) || std::isnan(other))
        return one + other;
    if (one == other)
        return (std::signbit(one) == least) ? one : other;
    return ((one < other) == least) ? one : other;
}

template <class Float>
Bits float_op(Op op, Bits one, Bits other, Bits third) {
    const auto a = float_of<Float>(one), b = float_of<Float>(other), c = float_of<Float>(third);
    constexpr Bits sign = Bits{1} << (sizeof(Float) * 8 - 1);
    switch (op) {
        case Op::f_add:
            return bits_of<Float>(a + b);
        case Op::f_sub:
            return bits_of<Float>(a - b);
        case Op::f_mul:
            return bits_of<Float>(a * b);
        case Op::f_div:
            return bits_of<Float>(a / b);
        case Op::f_min:
            return bits_of<Float>(lesser(a, b, true));
        case Op::f_max:
            return bits_of<Float>(lesser(a, b, false));
        case Op::f_neg:
            return one ^ sign;
        case Op::f_abs:
            return one & ~sign;
        case Op::f_sqrt:
            return bits_of<Float>(std::sqrt(a));
        case Op::f_ceil:
            return bits_of<Float>(std::ceil(a));
        case Op::f_floor:
            return bits_of<Float>(std::floor(a));
        case Op::f_trunc:
            return bits_of<Float>(std::trunc(a));
        case Op::f_nearest:
            return bits_of<Float>(std::nearbyint(a));
        case Op::f_fma:
            return bits_of<Float>(std::fma(a, b, c));
        default:
            return 0;
    }
}
Bits float_op(int width, Op op, Bits one, Bits other = 0, Bits third = 0) {
    return width == 4 ? float_op<float>(op, one, other, third)
                      : float_op<double>(op, one, other, third);
}

template <class Float>
bool float_holds(Op op, Bits one, Bits other) {
    const auto a = float_of<Float>(one), b = float_of<Float>(other);
    return op == Op::f_eq ? a == b : op == Op::f_lt ? a < b : a <= b;
}
bool float_holds(int width, Op op, Bits one, Bits other) {
    return width == 4 ? float_holds<float>(op, one, other) : float_holds<double>(op, one, other);
}

Bits to_float(int width, bool by_sign, Bits value, int from) {
    if (width == 4)
        return bits_of<float>(by_sign ? static_cast<float>(signed_of(value, from))
                                      : static_cast<float>(value));
    return bits_of<double>(by_sign ? static_cast<double>(signed_of(value, from))
                                   : static_cast<double>(value));
}

// Toward zero, held to what an integer of `bits` bits can say; of a NaN, 0.
Bits to_integer(double value, bool by_sign, int bits) {
    if (std::isnan(value))
        return 0;
    const double whole = std::trunc(value);
    if (by_sign) {
        const double limit = std::ldexp(1.0, bits - 1);
        if (whole < -limit)
            return cut(Bits{1} << (bits - 1), bits);
        if (whole >= limit)
            return cut((Bits{1} << (bits - 1)) - 1, bits);
        return cut(static_cast<Bits>(static_cast<std::int64_t>(whole)), bits);
    }
    if (whole <= 0)
        return 0;
    if (whole >= std::ldexp(1.0, bits))
        return cut(~Bits{0}, bits);
    return static_cast<Bits>(whole);
}
double as_double(int width, Bits value) {
    return width == 4 ? static_cast<double>(float_of<float>(value)) : float_of<double>(value);
}

// The S-box of AES: p runs over the non-zero bytes as the powers of 3 and q over their inverses,
// and each inverse goes through the affine map (FIPS 197, §5.1.1). `back` is the box the other way.
constexpr std::array<std::uint8_t, 256> substitution(bool back) {
    std::array<std::uint8_t, 256> out{}, inverse{};
    std::uint8_t p = 1, q = 1;
    const auto turned = [](std::uint8_t value, int by) {
        return static_cast<std::uint8_t>(value << by | value >> (8 - by));
    };
    do {
        p = static_cast<std::uint8_t>(p ^ (p << 1) ^ (p & 0x80 ? 0x1b : 0));
        q = static_cast<std::uint8_t>(q ^ (q << 1));
        q = static_cast<std::uint8_t>(q ^ (q << 2));
        q = static_cast<std::uint8_t>(q ^ (q << 4));
        if (q & 0x80)
            q ^= 0x09;
        out[p] = static_cast<std::uint8_t>(q ^ turned(q, 1) ^ turned(q, 2) ^ turned(q, 3) ^
                                           turned(q, 4) ^ 0x63);
    } while (p != 1);
    out[0] = 0x63;
    for (int i = 0; i < 256; ++i)
        inverse[out[static_cast<std::size_t>(i)]] = static_cast<std::uint8_t>(i);
    return back ? inverse : out;
}

Bytes by_lanes(const Bytes& one, const Bytes& other, int width, auto act) {
    Bytes made{};
    for (int at = 0; at < 16 / width; ++at)
        set_lane(made, at, width, act(lane_at(one, at, width), lane_at(other, at, width)));
    return made;
}

Bytes lanes_of(Op op, const Bytes& one, const Bytes& other, int width) {
    const int bits = width * 8;
    const auto ones = [](bool which) { return which ? ~Bits{0} : 0; };
    return by_lanes(one, other, width, [&](Bits a, Bits b) -> Bits {
        const auto sa = signed_of(a, bits), sb = signed_of(b, bits);
        const auto clamp_signed = [bits](std::int64_t value) {
            const auto most = (std::int64_t{1} << (bits - 1)) - 1;
            return static_cast<Bits>(std::clamp(value, -most - 1, most));
        };
        switch (op) {
            case Op::lanes_add:
                return a + b;
            case Op::lanes_sub:
                return a - b;
            case Op::lanes_mul:
                return a * b;
            case Op::lanes_eq:
                return ones(a == b);
            case Op::lanes_lt_s:
                return ones(sa < sb);
            case Op::lanes_lt_u:
                return ones(a < b);
            case Op::lanes_le_s:
                return ones(sa <= sb);
            case Op::lanes_le_u:
                return ones(a <= b);
            case Op::lanes_min_s:
                return sa < sb ? a : b;
            case Op::lanes_min_u:
                return a < b ? a : b;
            case Op::lanes_max_s:
                return sa > sb ? a : b;
            case Op::lanes_max_u:
                return a > b ? a : b;
            case Op::lanes_neg:
                return 0 - a;
            case Op::lanes_abs:
                return sa < 0 ? 0 - a : a;
            case Op::lanes_popcount:
                return static_cast<Bits>(std::popcount(a));
            case Op::lanes_add_sat_s:
                return clamp_signed(sa + sb);
            case Op::lanes_sub_sat_s:
                return clamp_signed(sa - sb);
            case Op::lanes_add_sat_u:
                return std::min(a + b, cut(~Bits{0}, bits));
            case Op::lanes_sub_sat_u:
                return a > b ? a - b : 0;
            case Op::lanes_avg_u:
                return (a + b + 1) >> 1;
            default:
                return 0;
        }
    });
}

}  // namespace

std::optional<Word> evaluate(const Function& function, const Instruction& each,
                             std::span<const Word> operands, std::span<const Type> types) {
    if (!is_pure(each.op))
        return std::nullopt;
    const auto given = [&](std::size_t i) { return operands[i].low; };
    const auto whole = [&](std::size_t i) { return bytes_of(operands[i]); };
    const int bits = width_of(each.type);
    const bool vector = each.type == Type::v128;
    const int lane = each.extra;
    switch (each.op) {
        case Op::constant:
        case Op::place:  // here everything is placed at 0
            return Word{cut(static_cast<Bits>(each.immediate), bits)};
        case Op::add:
        case Op::sub:
        case Op::mul:
        case Op::mul_high_s:
        case Op::mul_high_u:
        case Op::div_s:
        case Op::div_u:
        case Op::bit_and:
        case Op::bit_or:
        case Op::bit_xor:
        case Op::shl:
        case Op::shr_s:
        case Op::shr_u:
        case Op::rotr:
            return Word{two(each.op, given(0), given(1), bits)};
        case Op::clz:
            return Word{static_cast<Bits>(std::countl_zero(given(0)) - (64 - bits))};
        case Op::ctz:
            return Word{given(0) ? static_cast<Bits>(std::countr_zero(given(0)))
                                 : static_cast<Bits>(bits)};
        case Op::popcount:
            return Word{static_cast<Bits>(std::popcount(given(0)))};
        case Op::byte_swap:
            return Word{std::byteswap(given(0)) >> (64 - bits)};
        case Op::bit_reverse:
            {
                Bits out = 0;
                for (int i = 0; i < bits; ++i)
                    out |= (given(0) >> i & 1) << (bits - 1 - i);
                return Word{out};
            }
        case Op::extend_u:
            return Word{cut(given(0), static_cast<int>(each.immediate))};
        case Op::extend_s:
            return Word{
                cut(static_cast<Bits>(signed_of(given(0), static_cast<int>(each.immediate))),
                    bits)};
        case Op::trunc:
            return Word{cut(given(0), 32)};
        case Op::bits_u:
            return Word{cut(given(0) >> each.immediate, lane)};
        case Op::bits_s:
            return Word{cut(static_cast<Bits>(signed_of(given(0) >> each.immediate, lane)), bits)};
        case Op::bits_insert:
            {
                const auto mask = cut(~Bits{0}, lane) << each.immediate;
                return Word{(given(0) & ~mask) | (given(1) << each.immediate & mask)};
            }
        case Op::eq:
        case Op::ne:
        case Op::lt_s:
        case Op::lt_u:
        case Op::le_s:
        case Op::le_u:
        case Op::carry_add:
        case Op::overflow_add:
        case Op::overflow_sub:
            return Word{holds(each.op, given(0), given(1), width_of(types[0]))};
        case Op::select:
            return given(0) ? operands[1] : operands[2];
        case Op::f_add:
        case Op::f_sub:
        case Op::f_mul:
        case Op::f_div:
        case Op::f_min:
        case Op::f_max:
        case Op::f_neg:
        case Op::f_abs:
        case Op::f_sqrt:
        case Op::f_ceil:
        case Op::f_floor:
        case Op::f_trunc:
        case Op::f_nearest:
        case Op::f_fma:
            {
                const auto count = operands.size();
                if (!vector)
                    return Word{float_op(bits / 8, each.op, given(0), count > 1 ? given(1) : 0,
                                         count > 2 ? given(2) : 0)};
                const auto one = whole(0), other = count > 1 ? whole(1) : Bytes{},
                           third = count > 2 ? whole(2) : Bytes{};
                Bytes made{};
                for (int at = 0; at < 16 / lane; ++at)
                    set_lane(made, at, lane,
                             float_op(lane, each.op, lane_at(one, at, lane),
                                      lane_at(other, at, lane), lane_at(third, at, lane)));
                return word_of(made);
            }
        case Op::f_eq:
        case Op::f_lt:
        case Op::f_le:
            if (!vector)
                return Word{float_holds(width_of(types[0]) / 8, each.op, given(0), given(1))};
            return word_of(by_lanes(whole(0), whole(1), lane, [&](Bits a, Bits b) {
                return float_holds(lane, each.op, a, b) ? ~Bits{0} : 0;
            }));
        case Op::convert_s:
        case Op::convert_u:
            {
                const bool by_sign = each.op == Op::convert_s;
                if (!vector)
                    return Word{to_float(bits / 8, by_sign, given(0), width_of(types[0]))};
                return word_of(by_lanes(whole(0), whole(0), lane, [&](Bits a, Bits) {
                    return to_float(lane, by_sign, a, lane * 8);
                }));
            }
        case Op::truncate_s:
        case Op::truncate_u:
            {
                const bool by_sign = each.op == Op::truncate_s;
                if (!vector)
                    return Word{
                        to_integer(as_double(width_of(types[0]) / 8, given(0)), by_sign, bits)};
                return word_of(by_lanes(whole(0), whole(0), lane, [&](Bits a, Bits) {
                    return to_integer(as_double(lane, a), by_sign, lane * 8);
                }));
            }
        case Op::f_demote:
        case Op::f_promote:
            {
                // Of a vector: the two lower singles as doubles, or the two doubles as singles
                // below two lanes of 0.
                const bool down = each.op == Op::f_demote;
                const auto made_of = [&](Bits a) {
                    return down ? bits_of<float>(static_cast<float>(float_of<double>(a)))
                                : bits_of<double>(static_cast<double>(float_of<float>(a)));
                };
                if (!vector)
                    return Word{made_of(given(0))};
                const auto one = whole(0);
                Bytes made{};
                for (int at = 0; at < 2; ++at)
                    set_lane(made, at, down ? 4 : 8, made_of(lane_at(one, at, down ? 8 : 4)));
                return word_of(made);
            }
        case Op::bitcast:
            return Word{given(0)};
        case Op::vector:
            return word_of(
                std::bit_cast<Bytes>(function.wide[static_cast<std::size_t>(each.immediate)]));
        case Op::splat:
            {
                Bytes made{};
                for (int at = 0; at < 16 / lane; ++at)
                    set_lane(made, at, lane, given(0));
                return word_of(made);
            }
        case Op::lane:
            return Word{lane_at(whole(0), static_cast<int>(each.immediate), lane)};
        case Op::lane_s:
            return Word{cut(static_cast<Bits>(
                                signed_of(lane_at(whole(0), static_cast<int>(each.immediate), lane),
                                          lane * 8)),
                            bits)};
        case Op::replace:
            {
                auto made = whole(0);
                set_lane(made, static_cast<int>(each.immediate), lane, given(1));
                return word_of(made);
            }
        case Op::shuffle:
            {
                const auto one = whole(0), other = whole(1);
                const auto& names = function.wide[static_cast<std::size_t>(each.immediate)];
                Bytes made{};
                for (std::size_t i = 0; i < 16; ++i)
                    if (const auto from = names[i]; from < 32)
                        made[i] = from < 16 ? one[from] : other[from - 16];
                return word_of(made);
            }
        case Op::pick:
            {
                const auto table = whole(0), names = whole(1);
                Bytes made{};
                for (std::size_t i = 0; i < 16; ++i)
                    made[i] = names[i] < 16 ? table[names[i]] : 0;
                return word_of(made);
            }
        case Op::vector_and:
            return Word{operands[0].low & operands[1].low, operands[0].high & operands[1].high};
        case Op::vector_or:
            return Word{operands[0].low | operands[1].low, operands[0].high | operands[1].high};
        case Op::vector_xor:
            return Word{operands[0].low ^ operands[1].low, operands[0].high ^ operands[1].high};
        case Op::vector_andnot:
            return Word{operands[0].low & ~operands[1].low, operands[0].high & ~operands[1].high};
        case Op::vector_not:
            return Word{~operands[0].low, ~operands[0].high};
        case Op::bit_select:
            return Word{(operands[0].low & operands[1].low) | (~operands[0].low & operands[2].low),
                        (operands[0].high & operands[1].high) |
                            (~operands[0].high & operands[2].high)};
        case Op::lanes_add:
        case Op::lanes_sub:
        case Op::lanes_mul:
        case Op::lanes_eq:
        case Op::lanes_lt_s:
        case Op::lanes_lt_u:
        case Op::lanes_le_s:
        case Op::lanes_le_u:
        case Op::lanes_min_s:
        case Op::lanes_min_u:
        case Op::lanes_max_s:
        case Op::lanes_max_u:
        case Op::lanes_add_sat_s:
        case Op::lanes_add_sat_u:
        case Op::lanes_sub_sat_s:
        case Op::lanes_sub_sat_u:
        case Op::lanes_avg_u:
            return word_of(lanes_of(each.op, whole(0), whole(1), lane));
        case Op::lanes_neg:
        case Op::lanes_abs:
        case Op::lanes_popcount:
            return word_of(lanes_of(each.op, whole(0), whole(0), lane));
        case Op::aes_sub:
        case Op::aes_unsub:
            {
                static constexpr auto forward = substitution(false), backward = substitution(true);
                auto made = whole(0);
                for (auto& byte : made)
                    byte = (each.op == Op::aes_sub ? forward : backward)[byte];
                return word_of(made);
            }
        case Op::carryless:
            {
                Word made;
                for (int k = 0; k < 64; ++k)
                    if (given(1) >> k & 1)
                        made.low ^= given(0) << k, made.high ^= k ? given(0) >> (64 - k) : 0;
                return made;
            }
        case Op::crc:
            {
                auto held = static_cast<std::uint32_t>(given(0));
                const auto polynomial = static_cast<std::uint32_t>(each.immediate);
                for (int k = 0; k < 8 * each.extra; ++k) {
                    const auto bit = (held ^ static_cast<std::uint32_t>(given(1) >> k)) & 1;
                    held = held >> 1 ^ (bit ? polynomial : 0);
                }
                return Word{held};
            }
        case Op::lanes_q15:
            return word_of(by_lanes(whole(0), whole(1), 2, [](Bits a, Bits b) {
                return static_cast<Bits>(
                    std::clamp<std::int64_t>((signed_of(a, 16) * signed_of(b, 16) + 0x4000) >> 15,
                                             -0x8000, 0x7fff));
            }));
        case Op::lanes_dot:
            {
                const auto one = whole(0), other = whole(1);
                Bytes made{};
                for (int at = 0; at < 4; ++at) {
                    std::int64_t sum = 0;
                    for (int k = 0; k < 2; ++k)
                        sum += signed_of(lane_at(one, 2 * at + k, 2), 16) *
                               signed_of(lane_at(other, 2 * at + k, 2), 16);
                    set_lane(made, at, 4, static_cast<Bits>(sum));
                }
                return word_of(made);
            }
        case Op::lanes_shl:
        case Op::lanes_shr_s:
        case Op::lanes_shr_u:
            {
                const int by = static_cast<int>(given(1) % static_cast<Bits>(lane * 8));
                return word_of(by_lanes(whole(0), whole(0), lane, [&](Bits a, Bits) -> Bits {
                    if (each.op == Op::lanes_shl)
                        return a << by;
                    if (each.op == Op::lanes_shr_u)
                        return a >> by;
                    return static_cast<Bits>(signed_of(a, lane * 8) >> by);
                }));
            }
        case Op::widen_low_s:
        case Op::widen_low_u:
        case Op::widen_high_s:
        case Op::widen_high_u:
            {
                const auto from = whole(0);
                const int half = lane / 2;
                const int first =
                    each.op == Op::widen_high_s || each.op == Op::widen_high_u ? 16 / lane : 0;
                const bool by_sign = each.op == Op::widen_low_s || each.op == Op::widen_high_s;
                Bytes made{};
                for (int at = 0; at < 16 / lane; ++at) {
                    const auto value = lane_at(from, first + at, half);
                    set_lane(made, at, lane,
                             by_sign ? static_cast<Bits>(signed_of(value, half * 8)) : value);
                }
                return word_of(made);
            }
        case Op::narrow:
        case Op::narrow_s:
        case Op::narrow_u:
            {
                const auto one = whole(0), other = whole(1);
                const int half = lane / 2, count = 16 / lane, width = half * 8;
                Bytes made{};
                for (int at = 0; at < count * 2; ++at) {
                    const auto value = lane_at(at < count ? one : other, at % count, lane);
                    Bits out = value;
                    const auto sign = signed_of(value, lane * 8);
                    if (each.op == Op::narrow_s)
                        out = static_cast<Bits>(
                            std::clamp<std::int64_t>(sign, -(std::int64_t{1} << (width - 1)),
                                                     (std::int64_t{1} << (width - 1)) - 1));
                    if (each.op == Op::narrow_u)
                        out = static_cast<Bits>(
                            std::clamp<std::int64_t>(sign, 0, (std::int64_t{1} << width) - 1));
                    set_lane(made, at, half, out);
                }
                return word_of(made);
            }
        default:
            break;
    }
    return std::nullopt;
}

namespace {

struct Runner {
    const Module& program;
    Machine& machine;
    int depth{0};
    // A `leave.to` on its way: its address, stack pointer and two words.
    std::optional<std::array<Bits, 4>> leaving{};

    std::expected<std::vector<Word>, Problem>
    call(std::uint32_t callee, std::span<const Word> arguments, const Problem& from) {
        if (callee < program.functions.size())
            return run(program.functions[callee], arguments);
        const auto& imported = program.imports[callee - program.functions.size()];
        if (!machine.imports)
            return std::unexpected(Problem{from.function, from.address,
                                           std::format("nothing does {}", imported.name)});
        auto out = machine.imports(imported, arguments, machine);
        if (!out)
            return std::unexpected(Problem{from.function, from.address,
                                           std::format("{}: {}", imported.name, out.error())});
        return std::move(*out);
    }

    Word& slot(std::int64_t index) {
        const auto at = static_cast<std::size_t>(index);
        if (at >= machine.slots.size())
            machine.slots.resize(at + 1);
        return machine.slots[at];
    }

    bool reaches(std::uint64_t from, std::uint64_t count) const {
        return from <= machine.memory.size() && machine.memory.size() - from >= count;
    }

    std::expected<std::vector<Word>, Problem> run(const Function& function,
                                                  std::span<const Word> arguments) {
        const auto fails = [&](std::uint64_t address, std::string what) {
            return std::unexpected(Problem{function.name, address, std::move(what)});
        };
        if (++depth > 2000)
            return fails(function.address, "calls too deep");
        std::vector<Word> values(function.values.size()), locals(function.locals.size()), moved,
            operand_words;
        std::vector<Type> operand_types;
        std::ranges::copy(arguments,
                          values.begin() + (arguments.empty() ? 0 : function.blocks[0].parameter));
        std::optional<Bits> entered_with;  // what `protect` was given
        std::uint32_t resumed = 0;
        std::array<Bits, 2> caught{};
        // Where the activation is come back into by what leaves, begin again; else it goes on
        // leaving.
        const auto comes_back = [&] {
            if (!entered_with || (*leaving)[1] >= *entered_with)
                return false;
            const auto found = std::ranges::find(function.resumes, (*leaving)[0]);
            if (found == function.resumes.end())
                return false;
            resumed = static_cast<std::uint32_t>(found - function.resumes.begin()) + 1;
            caught = {(*leaving)[2], (*leaving)[3]};
            leaving.reset();
            std::ranges::copy(arguments,
                              values.begin() +
                                  (arguments.empty() ? 0 : function.blocks[0].parameter));
            return true;
        };
        for (Block at = 0;;) {
            const auto& body = function.blocks[at];
            bool again = false;
            for (const auto& each : function.instructions_of(body)) {
                if (++machine.steps > machine.most_steps)
                    return fails(each.address, "too many steps");
                const auto operands = function.operands_of(each);
                const auto given = [&](std::size_t i) { return values[operands[i]].low; };
                if (is_pure(each.op)) {
                    operand_words.clear(), operand_types.clear();
                    for (const auto value : operands)
                        operand_words.push_back(values[value]),
                            operand_types.push_back(function.values[value]);
                    const auto made = evaluate(function, each, operand_words, operand_types);
                    if (!made)
                        return fails(each.address, "no such operation");
                    values[each.result] = *made;
                    continue;
                }
                switch (each.op) {
                    case Op::load:
                    case Op::load_s:
                        {
                            const auto from = given(0) + static_cast<Bits>(each.immediate);
                            if (!reaches(from, each.extra))
                                return fails(each.address,
                                             std::format("a load at {:#x}, past the memory", from));
                            Bytes made{};
                            std::memcpy(made.data(), machine.memory.data() + from, each.extra);
                            auto out = word_of(made);
                            if (each.op == Op::load_s)
                                out = cut(static_cast<Bits>(signed_of(out.low, each.extra * 8)),
                                          width_of(each.type));
                            values[each.result] = out;
                            break;
                        }
                    case Op::store:
                        {
                            const auto to = given(0) + static_cast<Bits>(each.immediate);
                            if (!reaches(to, each.extra))
                                return fails(each.address,
                                             std::format("a store at {:#x}, past the memory", to));
                            const auto value = bytes_of(values[operands[1]]);
                            std::memcpy(machine.memory.data() + to, value.data(), each.extra);
                            break;
                        }
                    case Op::atomic_load:
                    case Op::atomic_store:
                    case Op::atomic_add:
                    case Op::atomic_and:
                    case Op::atomic_or:
                    case Op::atomic_xor:
                    case Op::atomic_swap:
                    case Op::atomic_cas:
                        {
                            const auto to = given(0);
                            if (!reaches(to, each.extra))
                                return fails(each.address,
                                             std::format("an access at {:#x}, past the memory",
                                                         to));
                            if (to % each.extra)
                                return fails(each.address,
                                             std::format("an access at {:#x}, which is not aligned",
                                                         to));
                            Bits old = 0;
                            std::memcpy(&old, machine.memory.data() + to, each.extra);
                            const int bits = each.extra * 8;
                            const auto rest = operands.size() > 1 ? given(1) : 0;
                            Bits made = old;
                            switch (each.op) {
                                case Op::atomic_store:
                                    made = rest;
                                    break;
                                case Op::atomic_add:
                                    made = old + rest;
                                    break;
                                case Op::atomic_and:
                                    made = old & rest;
                                    break;
                                case Op::atomic_or:
                                    made = old | rest;
                                    break;
                                case Op::atomic_xor:
                                    made = old ^ rest;
                                    break;
                                case Op::atomic_swap:
                                    made = rest;
                                    break;
                                case Op::atomic_cas:
                                    made = old == cut(rest, bits) ? given(2) : old;
                                    break;
                                default:
                                    break;
                            }
                            std::memcpy(machine.memory.data() + to, &made, each.extra);
                            if (each.result_count)
                                values[each.result] = old;
                            break;
                        }
                    case Op::fence:
                        break;
                    case Op::memory_copy:
                    case Op::memory_fill:
                        {
                            const auto to = given(0), count = given(2);
                            if (!reaches(to, count) ||
                                (each.op == Op::memory_copy && !reaches(given(1), count)))
                                return fails(each.address, "a run of bytes past the memory");
                            if (each.op == Op::memory_copy)
                                std::memmove(machine.memory.data() + to,
                                             machine.memory.data() + given(1), count);
                            else
                                std::memset(machine.memory.data() + to,
                                            static_cast<int>(given(1) & 0xff), count);
                            break;
                        }
                    case Op::get:
                        {
                            auto value = locals[static_cast<std::size_t>(each.immediate)];
                            if (each.type == Type::i32)
                                value = cut(value.low, 32);
                            values[each.result] = value;
                            break;
                        }
                    case Op::set:
                        locals[static_cast<std::size_t>(each.immediate)] = values[operands[0]];
                        break;
                    case Op::slot_get:
                        values[each.result] = slot(each.immediate);
                        break;
                    case Op::slot_set:
                        slot(each.immediate) = values[operands[0]];
                        break;
                    case Op::hear:
                        break;  // nobody asks a program for anything here
                    case Op::hold:
                        break;  // what a record would hold: there is one only where a copy is begun
                    case Op::held:
                    case Op::unwind:
                        return fails(each.address, "a copy of the program is not run here");
                    case Op::protect:
                        entered_with = given(0);
                        break;
                    case Op::resumed:
                        values[each.result] = Word{resumed};
                        break;
                    case Op::caught:
                        values[each.result] =
                            Word{caught[static_cast<std::size_t>(each.immediate)]};
                        break;
                    case Op::leave_to:
                        leaving = {given(0), given(1), given(2), given(3)};
                        if (comes_back())
                            again = true;
                        else
                            return --depth, std::vector<Word>{};
                        break;
                    case Op::call:
                    case Op::call_indirect:
                        {
                            std::vector<Word> all;
                            for (std::size_t i = each.op == Op::call ? 0 : 1; i < operands.size();
                                 ++i)
                                all.push_back(values[operands[i]]);
                            auto callee = each.callee;
                            if (each.op == Op::call_indirect) {
                                const auto found = program.callable.find(given(0));
                                if (found == program.callable.end())
                                    return fails(each.address,
                                                 std::
                                                     format("a call to {:#x}, where no function is",
                                                            given(0)));
                                callee = found->second;
                                if (*program.signature_of(callee) !=
                                    program.signatures[each.callee])
                                    return fails(each.address,
                                                 std::format("a call to {:#x} that does not fit "
                                                             "the function there",
                                                             given(0)));
                            }
                            const auto results =
                                call(callee, all, {function.name, each.address, {}});
                            if (!results)
                                return std::unexpected(results.error());
                            if (leaving) {
                                if (comes_back())
                                    again = true;
                                else
                                    return --depth, std::vector<Word>{};
                                break;
                            }
                            std::ranges::copy(*results, values.begin() +
                                                            (results->empty() ? 0 : each.result));
                            break;
                        }
                    default:
                        return fails(each.address, "no such operation");
                }
                if (again)
                    break;
            }
            if (again) {
                at = 0;
                continue;
            }
            std::uint32_t which = 0;
            switch (body.end) {
                case End::jump:
                    break;
                case End::branch:
                    which = values[body.on].low ? 0 : 1;
                    break;
                case End::choose:
                    which = static_cast<std::uint32_t>(
                        std::min<Bits>(values[body.on].low, body.edge_count - 1));
                    break;
                case End::give:
                    {
                        std::vector<Word> out;
                        for (const auto value : function.operands_of(body))
                            out.push_back(values[value]);
                        --depth;
                        return out;
                    }
                case End::trap:
                    return fails(body.address, "a trap");
                case End::none:
                    return fails(body.address, "a block that does not end");
            }
            // All of an edge's arguments are read before any parameter is written.
            const auto& edge = function.edges_of(body)[which];
            moved.clear();
            for (const auto value : function.arguments_of(edge))
                moved.push_back(values[value]);
            const auto& to = function.blocks[edge.to];
            std::ranges::copy(moved, values.begin() + (moved.empty() ? 0 : to.parameter));
            at = edge.to;
        }
    }
};

}  // namespace

std::expected<std::vector<Word>, Problem> run(const Module& program, std::uint32_t function,
                                              std::span<const Word> arguments, Machine& machine) {
    Runner runner{program, machine};
    auto out = runner.call(function, arguments, {});
    if (out && runner.leaving)
        return std::unexpected(Problem{{},
                                       0,
                                       std::format("left to {:#x}, where no activation resumes",
                                                   (*runner.leaving)[0])});
    return out;
}

}  // namespace okbc::ir
