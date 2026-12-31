// The operations of okir that wasm has none of, written with those it has: short ones in place,
// long ones as calls to helpers that are okir functions themselves, so that the interpreter holds
// them to the meaning they stand for.
module okbc.wasm;

import std;
import okbc.ir;
import :code;
import :features;

namespace okbc::wasm {

namespace {

using ir::Op;
using ir::Type;
using ir::Value;

// A function written op by op; `c` a constant, the rest named as their operations.
struct Make {
    ir::Builder& b;
    Value c(std::int64_t value) {
        return b.constant(Type::i64, value);
    }
    Value c32(std::int64_t value) {
        return b.constant(Type::i32, value);
    }
    Value op(Op what, Value one, Value other) {
        return b.make(what, b.type_of(one), {one, other});
    }
    Value add(Value one, Value other) {
        return op(Op::add, one, other);
    }
    Value sub(Value one, Value other) {
        return op(Op::sub, one, other);
    }
    Value mul(Value one, Value other) {
        return op(Op::mul, one, other);
    }
    Value and_(Value one, Value other) {
        return op(Op::bit_and, one, other);
    }
    Value or_(Value one, Value other) {
        return op(Op::bit_or, one, other);
    }
    Value xor_(Value one, Value other) {
        return op(Op::bit_xor, one, other);
    }
    Value shl(Value one, Value by) {
        return op(Op::shl, one, by);
    }
    Value shr(Value one, Value by) {
        return op(Op::shr_u, one, by);
    }
    Value cmp(Op what, Value one, Value other) {
        return b.make(what, Type::i32, {one, other});
    }
    Value eq(Value one, Value other) {
        return cmp(Op::eq, one, other);
    }
    Value ne(Value one, Value other) {
        return cmp(Op::ne, one, other);
    }
    Value sel(Value on, Value one, Value other) {
        return b.make(Op::select, b.type_of(one), {on, one, other});
    }
    Value clz(Value one) {
        return b.make(Op::clz, b.type_of(one), {one});
    }
    Value wide(Value one) {
        return b.make(Op::extend_u, Type::i64, {one}, 32);
    }
    // Where `on` holds, give `value`; the rest goes on in a new block.
    void give_if(Value on, Value value) {
        const auto out = b.block(), on_ = b.block();
        b.branch(on, out, on_);
        b.open(out);
        b.give(std::array{value});
        b.open(on_);
    }
};

ir::Signature binary(Type type) {
    return {{type, type}, {type}};
}
ir::Signature unary(Type type) {
    return {{type}, {type}};
}

ir::Function multiply_high(bool by_sign) {
    ir::Builder b{by_sign ? "okbc.mulhs" : "okbc.mulhu", binary(Type::i64)};
    Make m{b};
    const auto x = b.parameter(0, 0), y = b.parameter(0, 1);
    const auto low = m.c(0xffff'ffff), half = m.c(32);
    const auto a = m.shr(x, half), bb = m.and_(x, low), c = m.shr(y, half), d = m.and_(y, low);
    const auto lowest = m.mul(bb, d);
    const auto middle = m.add(m.mul(a, d), m.shr(lowest, half));
    const auto across = m.add(m.mul(bb, c), m.and_(middle, low));
    auto out = m.add(m.add(m.mul(a, c), m.shr(middle, half)), m.shr(across, half));
    if (by_sign) {
        const auto top = m.c(63);
        out = m.sub(out, m.and_(m.op(Op::shr_s, x, top), y));
        out = m.sub(out, m.and_(m.op(Op::shr_s, y, top), x));
    }
    b.give(std::array{out});
    return std::move(b).finish();
}

// The bytes, or the bits, of a value turned about: halves swapped, then halves of halves, and so
// on.
ir::Function turn(const std::string& name, Type type, bool bits) {
    ir::Builder b{name, unary(type)};
    Make m{b};
    const int width = ir::width_of(type);
    auto value = b.parameter(0, 0);
    const auto constant = [&](std::uint64_t pattern) {
        return b.constant(type,
                          static_cast<std::int64_t>(width == 32 ? pattern & 0xffff'ffff : pattern));
    };
    const std::array<std::pair<int, std::uint64_t>, 6> steps{{
        {1, 0x5555'5555'5555'5555},
        {2, 0x3333'3333'3333'3333},
        {4, 0x0f0f'0f0f'0f0f'0f0f},
        {8, 0x00ff'00ff'00ff'00ff},
        {16, 0x0000'ffff'0000'ffff},
        {32, 0x0000'0000'ffff'ffff},
    }};
    for (const auto& [by, pattern] : steps) {
        if (by >= width)
            break;
        if (!bits && by < 8)
            continue;
        const auto mask = constant(pattern), amount = constant(static_cast<std::uint64_t>(by));
        value = m.or_(m.shl(m.and_(value, mask), amount), m.and_(m.shr(value, amount), mask));
    }
    b.give(std::array{value});
    return std::move(b).finish();
}

// a·b + c of singles rounded once: the product is exact in a double, the sum is rounded to odd, and
// rounding that to a single is then right (S. Boldo, G. Melquiond, "Emulation of a FMA and
// correctly rounded sums", 2008).
ir::Function fused_single() {
    ir::Builder b{"okbc.fma32", {{Type::f32, Type::f32, Type::f32}, {Type::f32}}};
    Make m{b};
    const auto wide = [&](Value v) { return b.make(Op::f_promote, Type::f64, {v}); };
    const auto f = [&](Op what, Value one, Value other) {
        return b.make(what, Type::f64, {one, other});
    };
    const auto x = wide(b.parameter(0, 0)), y = wide(b.parameter(0, 1)),
               z = wide(b.parameter(0, 2));
    const auto p = f(Op::f_mul, x, y);
    const auto s = f(Op::f_add, p, z);
    const auto back = f(Op::f_sub, s, p);
    const auto error = f(Op::f_add, f(Op::f_sub, p, f(Op::f_sub, s, back)), f(Op::f_sub, z, back));
    const auto zero = b.make(Op::bitcast, Type::f64, {m.c(0)});
    const auto above = b.make(Op::f_lt, Type::i32, {zero, error}),
               below = b.make(Op::f_lt, Type::i32, {error, zero});
    const auto bits = b.make(Op::bitcast, Type::i64, {s});
    const auto positive = b.make(Op::f_lt, Type::i32, {zero, s});
    const auto inexact = m.or_(above, below);
    const auto even = m.eq(m.and_(bits, m.c(1)), m.c(0));
    // Towards the error: away from zero where their signs agree.
    const auto away = m.eq(above, positive);
    const auto next = m.add(bits, m.sel(away, m.c(1), m.c(-1)));
    const auto odd = m.sel(m.and_(inexact, even), next, bits);
    const auto out = b.make(Op::f_demote, Type::f32, {b.make(Op::bitcast, Type::f64, {odd})});
    b.give(std::array{out});
    return std::move(b).finish();
}

// The same of four singles at once, in lanes of doubles two at a time. Rounding the sum of a
// product and an addend to a double and that to a single is wrong only where the double falls
// halfway between two singles, which the lowest 29 bits show, or among the subnormal singles, which
// lie closer together: only then is the sum rounded to odd first.
ir::Function fused_singles() {
    ir::Builder b{"okbc.fma32x4", {{Type::v128, Type::v128, Type::v128}, {Type::v128}}};
    Make m{b};
    const auto two = [&](Op what, Value one, Value other) {
        return b.make(what, Type::v128, {one, other}, 0, 8);
    };
    const auto bits = [&](Op what, Value one, Value other) {
        return b.make(what, Type::v128, {one, other});
    };
    const auto every = [&](std::int64_t word) {
        return b.make(Op::splat, Type::v128, {b.constant(Type::i64, word)}, 0, 8);
    };
    const auto zero = every(0), one = every(1), back_by_one = every(-1);
    const auto beyond = every(0x1fff'ffff), halfway = every(0x1000'0000),
               normal = every(0x3810'0000'0000'0000);  // 2^-126
    struct Half {
        Value product, addend, sum;
    };
    const auto upper = [&](Value v) {
        return b.shuffle(v, v, {8, 9, 10, 11, 12, 13, 14, 15, 8, 9, 10, 11, 12, 13, 14, 15});
    };
    const auto half = [&](Value first, Value second, Value third) {
        const auto wide = [&](Value v) { return b.make(Op::f_promote, Type::v128, {v}, 0, 8); };
        const auto p = two(Op::f_mul, wide(first), wide(second));
        const auto z = wide(third);
        return Half{p, z, two(Op::f_add, p, z)};
    };
    const auto x = b.parameter(0, 0), y = b.parameter(0, 1), z = b.parameter(0, 2);
    const std::array<Half, 2> halves{half(x, y, z), half(upper(x), upper(y), upper(z))};
    const auto unsure = [&](const Half& each) {
        const auto size = b.make(Op::f_abs, Type::v128, {each.sum}, 0, 8);
        const auto small =
            bits(Op::vector_and, two(Op::f_lt, size, normal), two(Op::f_lt, zero, size));
        return bits(Op::vector_or, small,
                    two(Op::lanes_eq, bits(Op::vector_and, each.sum, beyond), halfway));
    };
    const auto any = bits(Op::vector_or, unsure(halves[0]), unsure(halves[1]));
    const auto lane = [&](int which) { return b.make(Op::lane, Type::i64, {any}, which, 8); };
    const auto joined = [&](Value low, Value high) {
        b.give(std::array{
            b.shuffle(low, high, {0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23})});
    };
    const auto narrowed = [&](Value v) { return b.make(Op::f_demote, Type::v128, {v}, 0, 4); };
    const auto careful = b.block(), plain = b.block();
    b.branch(m.ne(m.or_(lane(0), lane(1)), m.c(0)), careful, plain);
    b.open(plain);
    joined(narrowed(halves[0].sum), narrowed(halves[1].sum));
    b.open(careful);
    const auto odd = [&](const Half& each) {
        const auto [p, addend, sum] = each;
        const auto back = two(Op::f_sub, sum, p);
        const auto error = two(Op::f_add, two(Op::f_sub, p, two(Op::f_sub, sum, back)),
                               two(Op::f_sub, addend, back));
        const auto above = two(Op::f_lt, zero, error), below = two(Op::f_lt, error, zero),
                   positive = two(Op::f_lt, zero, sum);
        const auto inexact = bits(Op::vector_or, above, below);
        const auto even = two(Op::lanes_eq, bits(Op::vector_and, sum, one), zero);
        const auto away = two(Op::lanes_eq, above, positive);
        const auto next =
            two(Op::lanes_add, sum, b.make(Op::bit_select, Type::v128, {away, one, back_by_one}));
        return narrowed(
            b.make(Op::bit_select, Type::v128, {bits(Op::vector_and, inexact, even), next, sum}));
    };
    joined(odd(halves[0]), odd(halves[1]));
    return std::move(b).finish();
}

// a·b + c of doubles rounded once, in integers: the product of the significands in 128 bits, the
// addend brought to the same scale with what is shifted out kept in the lowest bit, the sum rounded
// to nearest even.
ir::Function fused_double(std::uint32_t high_of_product) {
    ir::Builder b{"okbc.fma64", {{Type::f64, Type::f64, Type::f64}, {Type::f64}}};
    Make m{b};
    const auto as_double = [&](Value bits) { return b.make(Op::bitcast, Type::f64, {bits}); };
    const auto x = b.parameter(0, 0), y = b.parameter(0, 1), z = b.parameter(0, 2);
    const auto bx = b.make(Op::bitcast, Type::i64, {x}), by = b.make(Op::bitcast, Type::i64, {y}),
               bz = b.make(Op::bitcast, Type::i64, {z});
    const auto fraction = m.c(0x000f'ffff'ffff'ffff), exponent_mask = m.c(0x7ff),
               fifty_two = m.c(52);
    const auto exponent = [&](Value bits) { return m.and_(m.shr(bits, fifty_two), exponent_mask); };
    const auto ex = exponent(bx), ey = exponent(by), ez = exponent(bz);
    const auto mx = m.and_(bx, fraction), my = m.and_(by, fraction), mz = m.and_(bz, fraction);
    const auto f = [&](Op what, Value one, Value other) {
        return b.make(what, Type::f64, {one, other});
    };
    // Infinities and NaNs: where the factors are finite, the answer is the addend's; else the plain
    // expression has it.
    const auto x_wild = m.eq(ex, exponent_mask), y_wild = m.eq(ey, exponent_mask),
               z_wild = m.eq(ez, exponent_mask);
    {
        const auto out = b.block(), on = b.block();
        b.branch(m.or_(x_wild, y_wild), out, on);
        b.open(out);
        b.give(std::array{f(Op::f_add, f(Op::f_mul, x, y), z)});
        b.open(on);
    }
    {
        const auto out = b.block(), on = b.block();
        b.branch(z_wild, out, on);
        b.open(out);
        b.give(std::array{f(Op::f_add, z, z)});
        b.open(on);
    }
    // A zero factor gives an exact zero, and the sum with it is exact; a zero addend leaves the
    // rounded product.
    const auto zero_x = m.eq(m.and_(bx, m.c(0x7fff'ffff'ffff'ffff)), m.c(0)),
               zero_y = m.eq(m.and_(by, m.c(0x7fff'ffff'ffff'ffff)), m.c(0));
    {
        const auto out = b.block(), on = b.block();
        b.branch(m.or_(zero_x, zero_y), out, on);
        b.open(out);
        b.give(std::array{f(Op::f_add, f(Op::f_mul, x, y), z)});
        b.open(on);
    }
    {
        const auto out = b.block(), on = b.block();
        b.branch(m.eq(m.and_(bz, m.c(0x7fff'ffff'ffff'ffff)), m.c(0)), out, on);
        b.open(out);
        b.give(std::array{f(Op::f_mul, x, y)});
        b.open(on);
    }
    // Significands with their leading bit at 52, exponents to match (subnormal ones brought up).
    const auto normal = [&](Value e, Value fraction_bits) {
        const auto sub = m.eq(e, m.c(0));
        const auto up = m.sub(m.clz(fraction_bits), m.c(11));
        const auto significand =
            m.sel(sub, m.shl(fraction_bits, up), m.or_(fraction_bits, m.c(0x0010'0000'0000'0000)));
        const auto power = m.sel(sub, m.sub(m.c(1), up), e);
        return std::pair{significand, power};
    };
    const auto [sx, px] = normal(ex, mx);
    const auto [sy, py] = normal(ey, my);
    const auto [sz, pz] = normal(ez, mz);
    // The product, shifted up by 20 so that its leading bit is at 124 or 125; the addend with its
    // at 124.
    const std::array<Value, 2> factors{sx, sy};
    const auto p_low = m.mul(sx, sy);
    const auto p_high = b.call(high_of_product, binary(Type::i64), factors);
    const auto twenty = m.c(20), forty_four = m.c(44);
    const auto ph = m.or_(m.shl(p_high, twenty), m.shr(p_low, forty_four)),
               pl = m.shl(p_low, twenty);
    const auto ep = m.sub(m.add(px, py), m.c(2 * 1075 + 20));
    const auto zh = m.shl(sz, m.c(8)), zl = m.c(0);
    const auto eq_exponent = m.sub(pz, m.c(1075 + 72));
    // What shifts one of them right: (high, low) by n ≥ 0, with every bit lost kept in the lowest
    // one.
    const auto sticky = [&](Value high, Value low, Value n) {
        const auto zero = m.c(0), sixty_four = m.c(64), one = m.c(1);
        const auto any = m.wide(m.ne(m.or_(high, low), zero));
        // n in 1…63
        const auto lost = m.wide(m.ne(m.shl(low, m.sub(sixty_four, n)), zero));
        const auto near_low = m.or_(m.or_(m.shr(low, n), m.shl(high, m.sub(sixty_four, n))), lost);
        const auto near_high = m.shr(high, n);
        // n in 64…127
        const auto k = m.sub(n, sixty_four);
        const auto dropped = m.sel(m.eq(k, zero), zero, m.shl(high, m.sub(sixty_four, k)));
        const auto far_low = m.or_(m.shr(high, k), m.wide(m.ne(m.or_(dropped, low), zero)));
        const auto none = m.eq(n, zero), near = m.cmp(Op::lt_u, n, sixty_four),
                   far = m.cmp(Op::lt_u, n, m.c(128));
        static_cast<void>(one);
        const auto out_low = m.sel(none, low, m.sel(near, near_low, m.sel(far, far_low, any)));
        const auto out_high = m.sel(none, high, m.sel(near, near_high, zero));
        return std::pair{out_high, out_low};
    };
    const auto distance = m.sub(ep, eq_exponent);
    const auto product_larger = m.cmp(Op::le_s, m.c(0), distance);
    const auto zero = m.c(0);
    const auto [zsh, zsl] = sticky(zh, zl, m.sel(product_larger, distance, zero));
    const auto [psh, psl] = sticky(ph, pl, m.sel(product_larger, zero, m.sub(zero, distance)));
    const auto scale = m.sel(product_larger, ep, eq_exponent);
    // Add, or take the smaller from the larger, by the signs.
    const auto sign_product = m.shr(m.xor_(bx, by), m.c(63)), sign_addend = m.shr(bz, m.c(63));
    const auto same = m.eq(sign_product, sign_addend);
    const auto sum_low = m.add(psl, zsl);
    const auto sum_high = m.add(m.add(psh, zsh), m.wide(m.cmp(Op::lt_u, sum_low, psl)));
    const auto product_wins =
        m.or_(m.cmp(Op::lt_u, zsh, psh), m.and_(m.eq(zsh, psh), m.cmp(Op::le_u, zsl, psl)));
    const auto difference = [&](Value ah, Value al, Value bh, Value bl) {
        return std::pair{m.sub(m.sub(ah, bh), m.wide(m.cmp(Op::lt_u, al, bl))), m.sub(al, bl)};
    };
    const auto [d1h, d1l] = difference(psh, psl, zsh, zsl);
    const auto [d2h, d2l] = difference(zsh, zsl, psh, psl);
    const auto rh = m.sel(same, sum_high, m.sel(product_wins, d1h, d2h)),
               rl = m.sel(same, sum_low, m.sel(product_wins, d1l, d2l));
    const auto sign = m.sel(same, sign_product, m.sel(product_wins, sign_product, sign_addend));
    m.give_if(m.eq(m.or_(rh, rl), zero), as_double(zero));  // they cancel: +0
    // Normalised: the leading bit at 127.
    const auto lead = m.sel(m.ne(rh, zero), m.clz(rh), m.add(m.c(64), m.clz(rl)));
    const auto in_word = m.cmp(Op::lt_u, lead, m.c(64));
    const auto shift_high =
        m.or_(m.shl(rh, lead), m.sel(m.eq(lead, zero), zero, m.shr(rl, m.sub(m.c(64), lead))));
    const auto nh = m.sel(in_word, shift_high, m.shl(rl, m.sub(lead, m.c(64))));
    const auto nl = m.sel(in_word, m.shl(rl, lead), zero);
    const auto power = m.add(m.sub(scale, lead), m.c(127 + 1023));
    // Rounded: 53 bits kept, fewer for a subnormal.
    const auto tiny = m.cmp(Op::le_s, power, zero);
    const auto shift = m.sel(tiny, m.sub(m.c(12), power), m.c(11));  // of the high word
    const auto one = m.c(1), sixty_three = m.c(63), sixty_four = m.c(64);
    const auto within = m.cmp(Op::lt_u, shift, sixty_four);
    const auto kept = m.sel(within, m.shr(nh, shift), zero);
    const auto round_bit = m.sel(within, m.and_(m.shr(nh, m.sub(shift, one)), one),
                                 m.sel(m.eq(shift, sixty_four), m.shr(nh, sixty_three), zero));
    const auto below_mask = m.sub(m.shl(one, m.sub(shift, one)), one);
    const auto remainder = m.sel(within, m.or_(m.and_(nh, below_mask), nl),
                                 m.sel(m.eq(shift, sixty_four),
                                       m.or_(m.and_(nh, m.c(0x7fff'ffff'ffff'ffff)), nl), one));
    const auto rest = m.wide(m.ne(remainder, zero));
    const auto up = m.and_(round_bit, m.or_(rest, m.and_(kept, one)));
    const auto rounded = m.add(kept, up);
    const auto signed_bit = m.shl(sign, sixty_three);
    // A normal result's leading bit (52) is added into the exponent field below it; a carry out
    // moves the exponent up.
    const auto field = m.sel(tiny, zero, m.sub(power, one));
    const auto whole = m.add(m.shl(field, m.c(52)), rounded);
    const auto infinite = m.or_(m.cmp(Op::le_s, m.c(0x7ff), power),
                                m.cmp(Op::le_u, m.c(0x7ff0'0000'0000'0000), whole));
    const auto out = m.sel(infinite, m.c(0x7ff0'0000'0000'0000), whole);
    b.give(std::array{as_double(m.or_(signed_bit, out))});
    return std::move(b).finish();
}

// ── AES ──
// The S-box by the vector-permute method (M. Hamburg, "Accelerating AES with vector permute
// instructions", 2009): a byte is taken as h·y + l over GF(16)[y]/(y² + y + λ), where its inverse
// needs only tables of 16, which `pick` reads without a table in the memory or a branch. The tables
// are worked out here.

struct Tables {
    std::array<std::uint8_t, 16> in_low{},
        in_high{};  // a nibble of the given byte, to its part of h·y + l
    std::array<std::uint8_t, 16> out_high{},
        out_low{};  // h and l of the inverse, to their parts of the result
    std::array<std::uint8_t, 16> log{}, power{}, square_by{}, inverse{};  // of GF(16); λh²
};

constexpr std::uint8_t times16(std::uint8_t a, std::uint8_t b) {
    std::uint8_t out = 0;
    for (int i = 0; i < 4; ++i) {
        if (b & 1)
            out ^= a;
        b = static_cast<std::uint8_t>(b >> 1);
        a = static_cast<std::uint8_t>(a << 1);
        if (a & 0x10)
            a ^= 0x13;  // x⁴ + x + 1
    }
    return out;
}

constexpr Tables tables_of_aes(bool back) {
    std::uint8_t lambda = 1;
    for (;; ++lambda) {  // y² + y + λ without a root
        bool root = false;
        for (std::uint8_t y = 0; y < 16; ++y)
            root = root || (times16(y, y) ^ y) == lambda;
        if (!root)
            break;
    }
    const auto times = [&](std::uint8_t a, std::uint8_t b) {
        const std::uint8_t ah = a >> 4, al = a & 15, bh = b >> 4, bl = b & 15;
        const auto hh = times16(ah, bh);
        const auto h = static_cast<std::uint8_t>(hh ^ times16(ah, bl) ^ times16(al, bh));
        const auto l = static_cast<std::uint8_t>(times16(hh, lambda) ^ times16(al, bl));
        return static_cast<std::uint8_t>(h << 4 | l);
    };
    // A root of the polynomial of AES, x⁸ + x⁴ + x³ + x + 1, among these: what x goes to.
    std::uint8_t beta = 2;
    for (;; ++beta) {
        std::array<std::uint8_t, 9> powers{1};
        for (int i = 1; i < 9; ++i)
            powers[static_cast<std::size_t>(i)] =
                times(powers[static_cast<std::size_t>(i - 1)], beta);
        if ((powers[8] ^ powers[4] ^ powers[3] ^ powers[1] ^ powers[0]) == 0)
            break;
    }
    std::array<std::uint8_t, 256> to{}, from{};  // between the bytes of AES and those of the tower
    for (int x = 0; x < 256; ++x) {
        std::uint8_t made = 0, power = 1;
        for (int i = 0; i < 8; ++i) {
            if (x >> i & 1)
                made ^= power;
            power = times(power, beta);
        }
        to[static_cast<std::size_t>(x)] = made;
        from[made] = static_cast<std::uint8_t>(x);
    }
    const auto turned = [](std::uint8_t value, int by) {
        return static_cast<std::uint8_t>(value << by | value >> (8 - by));
    };
    // The linear part of the affine map of the S-box, and of the one that undoes it.
    const auto affine = [&](std::uint8_t b) {
        return static_cast<std::uint8_t>(b ^ turned(b, 1) ^ turned(b, 2) ^ turned(b, 3) ^
                                         turned(b, 4));
    };
    const auto unaffine = [&](std::uint8_t b) {
        return static_cast<std::uint8_t>(turned(b, 1) ^ turned(b, 3) ^ turned(b, 6));
    };
    Tables out;
    for (std::uint8_t n = 0; n < 16; ++n) {
        const auto low = static_cast<std::size_t>(n);
        const auto high = static_cast<std::uint8_t>(n << 4);
        if (back) {
            out.in_low[low] = to[unaffine(n)];
            out.in_high[low] = static_cast<std::uint8_t>(to[unaffine(high)] ^ to[unaffine(0x63)]);
            out.out_high[low] = from[high];
            out.out_low[low] = from[n];
        } else {
            out.in_low[low] = to[n];
            out.in_high[low] = to[high];
            out.out_high[low] = static_cast<std::uint8_t>(affine(from[high]) ^ 0x63);
            out.out_low[low] = affine(from[n]);
        }
        out.square_by[low] = times16(lambda, times16(n, n));
        for (std::uint8_t m = 1; m < 16; ++m)
            if (times16(n, m) == 1)
                out.inverse[low] = m;
    }
    std::uint8_t at = 1;
    for (std::uint8_t i = 0; i < 15; ++i) {
        out.power[i] = at;
        out.log[at] = i;
        at = times16(at, 2);
    }
    out.power[15] = 1;
    out.log[0] = 0x40;  // past the table however it is added to another: a product with 0 is 0
    return out;
}

ir::Function substitute(const std::string& name, const Tables& tables) {
    ir::Builder b{name, unary(Type::v128)};
    const auto two = [&](Op op, Value one, Value other, std::uint8_t lane = 0) {
        return b.make(op, Type::v128, {one, other}, 0, lane);
    };
    const auto pick = [&](const std::array<std::uint8_t, 16>& table, Value names) {
        return two(Op::pick, b.vector(table), names);
    };
    const auto splat = [&](std::uint8_t value) {
        std::array<std::uint8_t, 16> bytes{};
        bytes.fill(value);
        return b.vector(bytes);
    };
    const auto four = b.constant(Type::i32, 4);
    const auto low_of = [&](Value value) { return two(Op::vector_and, value, splat(15)); };
    const auto high_of = [&](Value value) {
        return b.make(Op::lanes_shr_u, Type::v128, {value, four}, 0, 1);
    };
    // The product of two given by their logarithms: their sum taken below 15, and the power of it.
    const auto product = [&](Value one, Value other) {
        const auto sum = two(Op::lanes_add, one, other, 1);
        return pick(tables.power,
                    two(Op::lanes_min_u, sum, two(Op::lanes_sub, sum, splat(15), 1), 1));
    };
    const auto given = b.parameter(0, 0);
    const auto byte = two(Op::vector_xor, pick(tables.in_low, low_of(given)),
                          pick(tables.in_high, high_of(given)));
    const auto h = high_of(byte), l = low_of(byte);
    const auto log_h = pick(tables.log, h), log_l = pick(tables.log, l),
               log_both = pick(tables.log, two(Op::vector_xor, h, l));
    const auto norm =
        two(Op::vector_xor, pick(tables.square_by, h), product(log_l, log_both));  // λh² + l(h + l)
    const auto log_inverse = pick(tables.log, pick(tables.inverse, norm));
    const auto out = two(Op::vector_xor, pick(tables.out_high, product(log_h, log_inverse)),
                         pick(tables.out_low, product(log_both, log_inverse)));
    b.give(std::array{out});
    return std::move(b).finish();
}

// ── the carry-less multiply ──
// The low 64 bits of the product without carries, by products of integers whose bits are 4 apart,
// so that the carries stay below the bits kept (T. Pornin, BearSSL). The high half is the low one
// of the reversed operands, reversed.
ir::Function carryless_low() {
    ir::Builder b{"okbc.clmul.low", binary(Type::i64)};
    Make m{b};
    const auto x = b.parameter(0, 0), y = b.parameter(0, 1);
    const std::array<std::int64_t, 4> masks{0x1111'1111'1111'1111, 0x2222'2222'2222'2222,
                                            0x4444'4444'4444'4444,
                                            static_cast<std::int64_t>(0x8888'8888'8888'8888ull)};
    std::array<Value, 4> xs, ys;
    for (std::size_t i = 0; i < 4; ++i)
        xs[i] = m.and_(x, m.c(masks[i])), ys[i] = m.and_(y, m.c(masks[i]));
    Value out = m.c(0);
    for (std::size_t k = 0; k < 4; ++k) {
        Value sum = m.c(0);
        for (std::size_t i = 0; i < 4; ++i)
            sum = m.xor_(sum, m.mul(xs[i], ys[(k + 4 - i) % 4]));
        out = m.or_(out, m.and_(sum, m.c(masks[k])));
    }
    b.give(std::array{out});
    return std::move(b).finish();
}

ir::Function carryless(std::uint32_t low_half, std::uint32_t reversed) {
    ir::Builder b{"okbc.clmul", {{Type::i64, Type::i64}, {Type::v128}}};
    Make m{b};
    const auto x = b.parameter(0, 0), y = b.parameter(0, 1);
    const std::array both{x, y};
    const auto low = b.call(low_half, binary(Type::i64), both);
    const auto rx = b.call(reversed, unary(Type::i64), std::array{x}),
               ry = b.call(reversed, unary(Type::i64), std::array{y});
    const auto other = b.call(low_half, binary(Type::i64), std::array{rx, ry});
    const auto high = m.shr(b.call(reversed, unary(Type::i64), std::array{other}), m.c(1));
    const auto first = b.make(Op::splat, Type::v128, {low}, 0, 8);
    b.give(std::array{b.make(Op::replace, Type::v128, {first, high}, 1, 8)});
    return std::move(b).finish();
}

// ── CRC ──
// (crc, data, bits, polynomial), a bit at a time.
ir::Function checksum() {
    ir::Builder b{"okbc.crc", {{Type::i32, Type::i64, Type::i32, Type::i32}, {Type::i32}}};
    Make m{b};
    const auto polynomial = b.parameter(0, 3);
    const auto loop = b.block({Type::i32, Type::i64, Type::i32}), step = b.block(),
               done = b.block();
    b.jump(loop, std::array{b.parameter(0, 0), b.parameter(0, 1), b.parameter(0, 2)});
    b.open(loop);
    const auto held = b.parameter(loop, 0), data = b.parameter(loop, 1),
               left = b.parameter(loop, 2);
    b.branch(m.eq(left, m.c32(0)), done, step);
    b.open(done);
    b.give(std::array{held});
    b.open(step);
    const auto bit = m.and_(m.xor_(held, b.make(Op::trunc, Type::i32, {data})), m.c32(1));
    const auto next = m.xor_(m.shr(held, m.c32(1)), m.and_(polynomial, m.sub(m.c32(0), bit)));
    b.jump(loop, std::array{next, m.shr(data, m.c(1)), m.sub(left, m.c32(1))});
    return std::move(b).finish();
}

}  // namespace

ir::Module helper_module() {
    ir::Module program;
    auto& f = program.functions;
    f.push_back(multiply_high(false));
    f.push_back(multiply_high(true));
    f.push_back(turn("okbc.bswap32", Type::i32, false));
    f.push_back(turn("okbc.bswap64", Type::i64, false));
    f.push_back(turn("okbc.bitrev32", Type::i32, true));
    f.push_back(turn("okbc.bitrev64", Type::i64, true));
    f.push_back(fused_single());
    f.push_back(fused_double(0));  // the high half of a product is `okbc.mulhu`, the first
    f.push_back(fused_singles());
    f.push_back(substitute("okbc.aes.sub", tables_of_aes(false)));
    f.push_back(substitute("okbc.aes.unsub", tables_of_aes(true)));
    const auto low_half = static_cast<std::uint32_t>(f.size());
    f.push_back(carryless_low());
    f.push_back(carryless(low_half, 5));  // the reversal is `okbc.bitrev64`, the sixth
    f.push_back(checksum());
    return program;
}

namespace {

class Lowering {
public:
    Lowering(const ir::Module& program, const ir::Function& from, const Helpers& helpers)
        : program_{program},
          from_{from},
          helpers_{helpers},
          b_{from.name, from.signature, from.address},
          m_{b_} {}

    ir::Function run() {
        blocks_.assign(from_.blocks.size(), 0);
        map_.assign(from_.values.size(), ir::kNone);
        for (const auto type : from_.locals)
            b_.local(type);
        for (std::size_t i = 1; i < from_.blocks.size(); ++i) {
            const auto& body = from_.blocks[i];
            std::vector<Type> types;
            for (std::uint32_t p = 0; p < body.parameter_count; ++p)
                types.push_back(from_.values[body.parameter + p]);
            blocks_[i] = b_.block(std::span<const Type>(types));
        }
        for (std::size_t i = 0; i < from_.blocks.size(); ++i) {
            const auto& body = from_.blocks[i];
            for (std::uint32_t p = 0; p < body.parameter_count; ++p)
                map_[body.parameter + p] = b_.parameter(blocks_[i], p);
        }
        // Each value is given before it is used in the order dominators allow; blocks are written
        // in one.
        for (const auto i : order()) {
            if (i != 0)
                b_.open(blocks_[i]);
            const auto& body = from_.blocks[i];
            for (const auto& each : from_.instructions_of(body))
                rewrite(each);
            finish(body);
        }
        auto out = std::move(b_).finish();
        out.resumes = from_.resumes, out.kept = from_.kept, out.entries = from_.entries;
        return out;
    }
private:
    std::vector<std::size_t> order() const {
        std::vector<std::size_t> out;
        std::vector<bool> seen(from_.blocks.size(), false);
        std::vector<std::pair<std::size_t, std::size_t>> way;
        way.push_back({0, 0}), seen[0] = true;
        while (!way.empty()) {
            auto& [at, next] = way.back();
            const auto edges = from_.edges_of(from_.blocks[at]);
            if (next == edges.size()) {
                out.push_back(at);
                way.pop_back();
                continue;
            }
            const auto to = edges[next++].to;
            if (!seen[to])
                seen[to] = true, way.push_back({to, 0});
        }
        std::ranges::reverse(out);
        return out;
    }

    Value at(Value value) const {
        return map_[value];
    }

    void finish(const ir::BlockBody& body) {
        b_.read_from(body.address);
        const auto arguments = [&](const ir::Edge& edge) {
            std::vector<Value> out;
            for (const auto value : from_.arguments_of(edge))
                out.push_back(at(value));
            return out;
        };
        const auto edges = from_.edges_of(body);
        switch (body.end) {
            case ir::End::jump:
                b_.jump(blocks_[edges[0].to], arguments(edges[0]));
                break;
            case ir::End::branch:
                b_.branch(at(body.on), blocks_[edges[0].to], arguments(edges[0]),
                          blocks_[edges[1].to], arguments(edges[1]));
                break;
            case ir::End::choose:
                {
                    std::vector<std::pair<ir::Block, std::vector<Value>>> all;
                    for (const auto& edge : edges)
                        all.push_back({blocks_[edge.to], arguments(edge)});
                    b_.choose(at(body.on), all);
                    break;
                }
            case ir::End::give:
                {
                    std::vector<Value> out;
                    for (const auto value : from_.operands_of(body))
                        out.push_back(at(value));
                    b_.give(out);
                    break;
                }
            default:
                b_.trap();
                break;
        }
    }

    Value helper(std::string_view name, const ir::Signature& signature,
                 std::span<const Value> arguments) {
        return b_.call(helpers_.functions + helpers_.index.find(name)->second, signature,
                       arguments);
    }

    void copy(const ir::Instruction& each, std::span<const Value> operands) {
        std::vector<Type> results;
        for (std::uint32_t i = 0; i < each.result_count; ++i)
            results.push_back(from_.values[each.result + i]);
        auto like = each;
        // A call to an import is numbered past the functions, which now have the helpers after
        // them.
        if (each.op == Op::call && like.callee >= helpers_.functions)
            like.callee += static_cast<std::uint32_t>(helpers_.index.size());
        if (each.op == Op::vector || each.op == Op::shuffle) {
            const auto& bytes = from_.wide[static_cast<std::size_t>(each.immediate)];
            const auto made = each.op == Op::vector ? b_.vector(bytes)
                                                    : b_.shuffle(operands[0], operands[1], bytes);
            map_[each.result] = made;
            return;
        }
        const auto first = b_.repeat(like, operands, results);
        for (std::uint32_t i = 0; i < each.result_count; ++i)
            map_[each.result + i] = first + i;
    }

    void rewrite(const ir::Instruction& each) {
        b_.read_from(each.address);
        std::vector<Value> operands;
        for (const auto value : from_.operands_of(each))
            operands.push_back(at(value));
        const auto give = [&](Value value) { map_[each.result] = value; };
        const auto type = each.type;
        const int width = ir::width_of(type);
        const auto constant = [&](std::uint64_t value) {
            return b_.constant(type, static_cast<std::int64_t>(width == 32 ? value & 0xffff'ffff
                                                                           : value));
        };
        const int lane = each.extra;
        const auto splat = [&](std::uint64_t value, int width_lane) {
            return b_.make(Op::splat, Type::v128,
                           {width_lane == 8 ? m_.c(static_cast<std::int64_t>(value))
                                            : m_.c32(static_cast<std::int64_t>(value))},
                           0, static_cast<std::uint8_t>(width_lane));
        };
        const auto in_lanes = [&](Op op, Value one, Value other, int width_lane) {
            return b_.make(op, Type::v128, {one, other}, 0, static_cast<std::uint8_t>(width_lane));
        };
        const auto select_bits = [&](Value mask, Value ones, Value zeros) {
            return b_.make(Op::bit_select, Type::v128, {mask, ones, zeros});
        };
        switch (each.op) {
            case Op::mul_high_s:
            case Op::mul_high_u:
                if (width == 32) {
                    const auto op = each.op == Op::mul_high_s ? Op::extend_s : Op::extend_u;
                    const auto a = b_.make(op, Type::i64, {operands[0]}, 32),
                               bb = b_.make(op, Type::i64, {operands[1]}, 32);
                    give(b_.make(Op::trunc, Type::i32, {m_.shr(m_.mul(a, bb), m_.c(32))}));
                    return;
                }
                if (helpers_.features.wide_arithmetic)
                    break;
                give(helper(each.op == Op::mul_high_s ? "okbc.mulhs" : "okbc.mulhu",
                            binary(Type::i64), operands));
                return;
            case Op::byte_swap:
                give(helper(width == 32 ? "okbc.bswap32" : "okbc.bswap64", unary(type), operands));
                return;
            case Op::bit_reverse:
                give(
                    helper(width == 32 ? "okbc.bitrev32" : "okbc.bitrev64", unary(type), operands));
                return;
            case Op::aes_sub:
            case Op::aes_unsub:
                give(helper(each.op == Op::aes_sub ? "okbc.aes.sub" : "okbc.aes.unsub",
                            unary(Type::v128), operands));
                return;
            case Op::carryless:
                give(helper("okbc.clmul", {{Type::i64, Type::i64}, {Type::v128}}, operands));
                return;
            case Op::crc:
                {
                    const std::array all{operands[0], operands[1], m_.c32(8 * each.extra),
                                         m_.c32(each.immediate)};
                    give(helper("okbc.crc",
                                {{Type::i32, Type::i64, Type::i32, Type::i32}, {Type::i32}}, all));
                    return;
                }
            case Op::carry_add:
                {
                    const auto sum = m_.add(operands[0], operands[1]);
                    give(m_.cmp(Op::lt_u, sum, operands[0]));
                    return;
                }
            case Op::overflow_add:
            case Op::overflow_sub:
                {
                    const auto of = b_.type_of(operands[0]);
                    const int bits = ir::width_of(of);
                    const auto all = b_.constant(of, -1);
                    const auto a = operands[0], bb = operands[1];
                    const auto result = each.op == Op::overflow_add ? m_.add(a, bb) : m_.sub(a, bb);
                    const auto first =
                        each.op == Op::overflow_add ? m_.xor_(m_.xor_(a, bb), all) : m_.xor_(a, bb);
                    auto top =
                        m_.shr(m_.and_(first, m_.xor_(a, result)), b_.constant(of, bits - 1));
                    if (of == Type::i64)
                        top = b_.make(Op::trunc, Type::i32, {top});
                    give(top);
                    return;
                }
            case Op::bits_u:
                {
                    auto value = operands[0];
                    if (each.immediate)
                        value = m_.shr(value, constant(static_cast<std::uint64_t>(each.immediate)));
                    if (each.immediate + lane < width)
                        value = m_.and_(value, constant((std::uint64_t{1} << lane) - 1));
                    give(value);
                    return;
                }
            case Op::bits_s:
                {
                    auto value = operands[0];
                    if (width - each.immediate - lane)
                        value = m_.shl(value, constant(static_cast<std::uint64_t>(
                                                  width - each.immediate - lane)));
                    if (width - lane)
                        value = m_.op(Op::shr_s, value,
                                      constant(static_cast<std::uint64_t>(width - lane)));
                    give(value);
                    return;
                }
            case Op::bits_insert:
                {
                    const auto run =
                        lane >= 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << lane) - 1;
                    const auto mask = run << each.immediate;
                    auto part = operands[1];
                    if (each.immediate)
                        part = m_.shl(part, constant(static_cast<std::uint64_t>(each.immediate)));
                    give(m_.or_(m_.and_(operands[0], constant(~mask)),
                                m_.and_(part, constant(mask))));
                    return;
                }
            case Op::div_u:
            case Op::div_s:
                {
                    // wasm traps where okir gives 0 or the number itself: a divisor that could do
                    // so is put out of the way.
                    const auto divisor = from_.operands_of(each)[1];
                    if (safe_divisor(divisor, each.op == Op::div_s))
                        break;
                    const auto a = operands[0], bb = operands[1];
                    const auto none = m_.eq(bb, constant(0));
                    auto bad = none;
                    if (each.op == Op::div_s)
                        bad = m_.or_(none, m_.eq(bb, constant(~std::uint64_t{0})));
                    const auto quotient = b_.make(each.op, type, {a, m_.sel(bad, constant(1), bb)});
                    if (each.op == Op::div_u)
                        give(m_.sel(none, constant(0), quotient));
                    else
                        give(m_.sel(bad, m_.sel(none, constant(0), m_.sub(constant(0), a)),
                                    quotient));
                    return;
                }
            case Op::f_fma:
                if (helpers_.features.relaxed_simd)
                    break;
                if (type != Type::v128) {
                    const bool single = type == Type::f32;
                    const ir::Signature shape{{type, type, type}, {type}};
                    give(helper(single ? "okbc.fma32" : "okbc.fma64", shape, operands));
                    return;
                } else if (lane == 4) {
                    give(helper("okbc.fma32x4",
                                {{Type::v128, Type::v128, Type::v128}, {Type::v128}}, operands));
                    return;
                } else {
                    Value out = operands[2];
                    const ir::Signature shape{{Type::f64, Type::f64, Type::f64}, {Type::f64}};
                    for (int i = 0; i < 2; ++i) {
                        std::array<Value, 3> parts{};
                        for (int k = 0; k < 3; ++k) {
                            const auto one = b_.make(Op::lane, Type::i64,
                                                     {operands[static_cast<std::size_t>(k)]}, i, 8);
                            parts[static_cast<std::size_t>(k)] =
                                b_.make(Op::bitcast, Type::f64, {one});
                        }
                        const auto made = helper("okbc.fma64", shape, parts);
                        out = b_.make(Op::replace, Type::v128,
                                      {out, b_.make(Op::bitcast, Type::i64, {made})}, i, 8);
                    }
                    give(out);
                    return;
                }
            case Op::convert_s:
            case Op::convert_u:
            case Op::truncate_s:
            case Op::truncate_u:
                if (type == Type::v128 &&
                    lane == 8) {  // wasm has no 64-bit integer lanes to convert: one at a time
                    Value out = b_.vector({});
                    const bool to_float = each.op == Op::convert_s || each.op == Op::convert_u;
                    for (int i = 0; i < 2; ++i) {
                        auto value = b_.make(Op::lane, Type::i64, {operands[0]}, i, 8);
                        if (to_float)
                            value = b_.make(Op::bitcast, Type::i64,
                                            {b_.make(each.op, Type::f64, {value})});
                        else
                            value = b_.make(each.op, Type::i64,
                                            {b_.make(Op::bitcast, Type::f64, {value})});
                        out = b_.make(Op::replace, Type::v128, {out, value}, i, 8);
                    }
                    give(out);
                    return;
                }
                break;
            case Op::lanes_mul:
                if (lane ==
                    1) {  // no i8x16.mul: both halves as 16 bits, then the lower byte of each
                    const auto low =
                        in_lanes(Op::lanes_mul,
                                 b_.make(Op::widen_low_u, Type::v128, {operands[0]}, 0, 2),
                                 b_.make(Op::widen_low_u, Type::v128, {operands[1]}, 0, 2), 2);
                    const auto high =
                        in_lanes(Op::lanes_mul,
                                 b_.make(Op::widen_high_u, Type::v128, {operands[0]}, 0, 2),
                                 b_.make(Op::widen_high_u, Type::v128, {operands[1]}, 0, 2), 2);
                    give(b_.shuffle(low, high,
                                    {0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30}));
                    return;
                }
                break;
            case Op::lanes_lt_u:
            case Op::lanes_le_u:
                if (lane == 8) {
                    const auto top = splat(0x8000'0000'0000'0000, 8);
                    give(in_lanes(each.op == Op::lanes_lt_u ? Op::lanes_lt_s : Op::lanes_le_s,
                                  b_.make(Op::vector_xor, Type::v128, {operands[0], top}),
                                  b_.make(Op::vector_xor, Type::v128, {operands[1], top}), 8));
                    return;
                }
                break;
            case Op::lanes_min_s:
            case Op::lanes_min_u:
            case Op::lanes_max_s:
            case Op::lanes_max_u:
                if (lane == 8) {
                    const bool by_sign = each.op == Op::lanes_min_s || each.op == Op::lanes_max_s;
                    const bool least = each.op == Op::lanes_min_s || each.op == Op::lanes_min_u;
                    auto a = operands[0], bb = operands[1];
                    auto x = a, y = bb;
                    if (!by_sign) {
                        const auto top = splat(0x8000'0000'0000'0000, 8);
                        x = b_.make(Op::vector_xor, Type::v128, {a, top}),
                        y = b_.make(Op::vector_xor, Type::v128, {bb, top});
                    }
                    const auto less = in_lanes(Op::lanes_lt_s, x, y, 8);
                    give(least ? select_bits(less, a, bb) : select_bits(less, bb, a));
                    return;
                }
                break;
            case Op::narrow:
            case Op::narrow_s:
            case Op::narrow_u:
                {
                    if (each.op != Op::narrow && lane < 8)
                        break;  // wasm has these
                    auto a = operands[0], bb = operands[1];
                    if (each.op != Op::narrow) {
                        const auto most =
                            splat(each.op == Op::narrow_s ? 0x7fff'ffff : 0xffff'ffff, 8);
                        const auto least =
                            splat(each.op == Op::narrow_s ? 0xffff'ffff'8000'0000 : 0, 8);
                        for (auto* one : {&a, &bb}) {
                            *one = select_bits(in_lanes(Op::lanes_lt_s, most, *one, 8), most, *one);
                            *one =
                                select_bits(in_lanes(Op::lanes_lt_s, *one, least, 8), least, *one);
                        }
                    }
                    std::array<std::uint8_t, 16> names{};
                    const int half = lane / 2, count = 16 / lane;
                    for (int i = 0; i < 2 * count; ++i)
                        for (int k = 0; k < half; ++k)
                            names[static_cast<std::size_t>(i * half + k)] =
                                static_cast<std::uint8_t>(
                                    (i < count ? i * lane : 16 + (i - count) * lane) + k);
                    give(b_.shuffle(a, bb, names));
                    return;
                }
            case Op::shuffle:
                {
                    // wasm's shuffle names 32 bytes; a name past them is a 0, taken from a zero
                    // operand or masked out.
                    auto names = from_.wide[static_cast<std::size_t>(each.immediate)];
                    const bool zeros =
                        std::ranges::any_of(names, [](std::uint8_t n) { return n >= 32; });
                    if (!zeros)
                        break;
                    const bool second = std::ranges::any_of(names, [](std::uint8_t n) {
                        return n >= 16 && n < 32;
                    });
                    if (!second) {
                        for (auto& n : names)
                            if (n >= 32)
                                n = 16;
                        give(b_.shuffle(operands[0], b_.vector({}), names));
                    } else {
                        std::array<std::uint8_t, 16> mask{};
                        for (std::size_t i = 0; i < 16; ++i) {
                            mask[i] = names[i] < 32 ? 0xff : 0;
                            if (names[i] >= 32)
                                names[i] = 0;
                        }
                        give(b_.make(Op::vector_and, Type::v128,
                                     {b_.shuffle(operands[0], operands[1], names),
                                      b_.vector(mask)}));
                    }
                    return;
                }
            default:
                break;
        }
        copy(each, operands);
    }

    bool safe_divisor(Value value, bool by_sign) const {
        for (const auto& each : from_.instructions)
            if (each.result_count == 1 && each.result == value) {
                if (each.op != Op::constant)
                    return false;
                const auto bits = ir::width_of(each.type) == 32
                                      ? static_cast<std::uint64_t>(each.immediate) & 0xffff'ffff
                                      : static_cast<std::uint64_t>(each.immediate);
                const auto all = ir::width_of(each.type) == 32 ? 0xffff'ffffull : ~0ull;
                return bits != 0 && (!by_sign || bits != all);
            }
        return false;
    }

    const ir::Module& program_;
    const ir::Function& from_;
    const Helpers& helpers_;
    ir::Builder b_;
    Make m_;
    std::vector<ir::Block> blocks_;
    std::vector<Value> map_;
};

}  // namespace

ir::Function lower(const ir::Module& program, const ir::Function& function,
                   const Helpers& helpers) {
    return Lowering{program, function, helpers}.run();
}

}  // namespace okbc::wasm
