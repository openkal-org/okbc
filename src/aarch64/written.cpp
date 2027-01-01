// Code that a program wrote into its memory as it ran, as an image: nothing records its functions,
// and nothing says that its parts keep a convention with each other. So what an entry leads to is
// read as one function (Lifter::discover): a call within the code is a jump, and a return goes to
// where such a call stands, or out. What else lies there, which may be older code, other code or
// none, is not looked at.
module;

module okbc.aarch64;

import std;
import okbc.image;
import :lifter;

namespace okbc::aarch64 {

std::expected<image::Image, Gap> written(std::span<const std::byte> bytes, std::uint64_t at,
                                         std::optional<std::uint64_t> entry) {
    const auto refuse = [](std::uint64_t address, std::string what) {
        return std::unexpected(Gap{{}, address, "", std::move(what)});
    };
    constexpr std::uint64_t kUnit = 65536, kMost = std::uint64_t{1} << 31;
    if (at % 4 || at < kUnit || at > kMost || bytes.size() > kMost - at)
        return refuse(at, "code does not lie at this address in a program's memory");
    // The image begins with the unit of memory the code begins in; what lies before the code there
    // is not the code's.
    const auto base = at / kUnit * kUnit, begin = at - base, end = begin + bytes.size() / 4 * 4;
    image::Image out;
    out.memory.assign(begin, std::byte{0});
    out.memory.append_range(bytes);
    out.code.push_back({begin, end});
    if (!entry)
        return out;
    if (*entry % 4 || *entry < at || *entry - base >= end)
        return refuse(*entry, "no instruction of the code lies at this address");
    out.functions.push_back({.address = *entry - base, .size = 0, .name = {}});
    return out;
}

// The addresses of the code that an instruction, with those behind it, makes: what ADR names, and
// what MOVZ and the MOVKs that follow it put together.
std::optional<std::uint64_t> made_within(const Context& context, std::uint64_t at) {
    const auto word = context.word_at(at);
    std::uint64_t made = 0;
    if ((word & 0x9f000000) == 0x10000000) {  // ADR
        const auto offset = sign_extend(field(word, 23, 5) << 2 | field(word, 30, 29), 21);
        made = at + static_cast<std::uint64_t>(offset);
    } else if ((word & 0xff800000) == 0xd2800000) {  // MOVZ of 64 bits
        const auto part = [](std::uint32_t of) {
            return std::uint64_t{field(of, 20, 5)} << (16 * field(of, 22, 21));
        };
        made = part(word);
        for (auto next = at + 4; next <= at + 12; next += 4) {
            const auto more = context.word_at(next);
            if ((more & 0xff80001f) != (0xf2800000 | field(word, 4, 0)))  // MOVK of the same
                break;
            made |= part(more);
        }
        made -= context.base;
    } else {
        return std::nullopt;
    }
    if (made % 4 || !context.image.in_code(made) || !is_code(context.image, made, made))
        return std::nullopt;
    return made;
}

// The registers that go on with the program where nothing says what goes there by an address takes:
// all but those a call hands over as it does anywhere (x0 … x8, x29, x30, sp, v0 … v7), and x18.
constexpr Registers kGoOn{(std::uint64_t{0x1ff} << 9) | (std::uint64_t{0x3ff} << 19) |
                              (std::uint64_t{1} << 32),
                          0xffffff00};

// What is gone to takes the registers it reads that are no arguments from below the stack pointer,
// where the code that went there has put them (`go_out`), and its own link register tells it where
// it is left. One that is a place of the code itself is another activation's, and is none here.
void Lifter::begin_written() {
    Registers reads;
    for (const auto& [start, block] : blocks_)
        for (auto at = block.begin; at < block.end; at += 4)
            reads |= uses_of(word_of(at)).reads;
    take_back(goes_out_ ? kGoOn : reads & kGoOn, build_.parameter(0, kArguments));
    const auto link = x(30);
    const auto own = compare(Op::lt_u, two(Op::sub, link, placed_at(code_begin())),
                             i64(static_cast<std::int64_t>(end_ - code_begin())));
    set(30, build_.make(Op::select, Type::i64, {own, i64(1), link}));
    left_by_ = build_.local(Type::i64), returning_ = build_.local(Type::i32);
    build_.set(left_by_, x(30)), build_.set(returning_, i32(0));
}

std::uint64_t Lifter::code_begin() const {
    return context_.image.code.front().begin;
}

// On at an address: a return, or a jump to where it is not known. Where the code has places to come
// back to, they ask one block for which it is.
void Lifter::go_by(Value address, bool returns) {
    if (shared_) {
        build_.set(jumped_, address), build_.set(returning_, i32(returns));
        build_.jump(dispatch_);
        return;
    }
    if (!returns)
        go_out(address);
    leave();
}

void Lifter::go_out(Value address) {
    hand(kGoOn, build_.get(Type::i64, kSp), x(30));
    tail_ = true;
    call_through(address);
    tail_ = false;
}

void Lifter::write_ways_on() {
    at_.reset();
    build_.open(dispatch_);
    build_.read_from(context_.base + function_.address);
    const auto address = build_.get(Type::i64, jumped_);
    const auto elsewhere = build_.block();
    const auto narrow = [&](this const auto& self, std::size_t from, std::size_t past) -> void {
        if (past - from == 1) {
            build_.branch(compare(Op::eq, address, placed_at(landings_[from])),
                          block_to(landings_[from]), elsewhere);
            return;
        }
        const auto half = (from + past) / 2;
        const auto low = build_.block(), high = build_.block();
        build_.branch(compare(Op::lt_u, address, placed_at(landings_[half])), low, high);
        build_.open(low), self(from, half);
        build_.open(high), self(half, past);
    };
    narrow(0, landings_.size());
    // It leaves where it returns, or goes to where it came from by another way than a return.
    const auto leaves = build_.block(), asks = build_.block(), goes = build_.block();
    build_.open(elsewhere);
    build_.branch(build_.get(Type::i32, returning_), leaves, asks);
    build_.open(asks);
    build_.branch(compare(Op::eq, address, build_.get(Type::i64, left_by_)), leaves, goes);
    build_.open(leaves);
    leave();
    // What is gone to returns to where the link register says. A place of the code that is not
    // known as one would return with the registers it has, which do not come back: where a part
    // called within goes to one, this ends.
    build_.open(goes);
    const auto within = [&](Value at) {
        return compare(Op::lt_u, two(Op::sub, at, placed_at(code_begin())),
                       i64(static_cast<std::int64_t>(end_ - code_begin())));
    };
    const auto lost = build_.block(), on = build_.block();
    build_.branch(build_.make(Op::bit_and, Type::i32, {within(address), within(x(30))}), lost, on);
    build_.open(lost);
    build_.trap();
    build_.open(on);
    go_out(address);
    build_.set(jumped_, x(30)), build_.set(returning_, i32(1));
    build_.jump(dispatch_);
}

}  // namespace okbc::aarch64
