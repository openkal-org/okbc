// What must hold of a module, looked at in full: every step of the compiler is followed by this.
module okbc.ir;

import std;

namespace okbc::ir {

namespace {

bool integer(Type type) {
    return type == Type::i32 || type == Type::i64;
}
bool floating(Type type) {
    return type == Type::f32 || type == Type::f64;
}

class Verifier {
public:
    Verifier(const Module& program, const Function& function, std::vector<Problem>& problems)
        : program_{program}, function_{function}, problems_{problems} {}

    void look() {
        if (function_.blocks.empty())
            return says(function_.address, "it has no block");
        if (!bounded())
            return;
        over_ = dominators(function_);
        // Where each block lies in the tree of dominators, so that "a dominates b" is two
        // comparisons.
        number_tree();
        given_.assign(function_.values.size(), {kNone, 0});
        for (Block at = 0; at < function_.blocks.size(); ++at)
            gives(at);
        const auto& first = function_.blocks[0];
        if (!fits(types(first.parameter, first.parameter_count), function_.signature.takes))
            says(function_.address, "its first block does not take what the function takes");
        for (Block at = 0; at < function_.blocks.size(); ++at)
            looks(at);
    }
private:
    void says(std::uint64_t address, std::string what) {
        problems_.push_back({function_.name, address, std::move(what)});
    }

    // Every index leads into its array: nothing below asks again.
    bool bounded() {
        const auto before = problems_.size();
        const auto within = [](std::uint64_t first, std::uint64_t count, std::size_t size) {
            return first + count <= size;
        };
        for (const auto& body : function_.blocks) {
            if ((body.parameter_count &&
                 !within(body.parameter, body.parameter_count, function_.values.size())) ||
                !within(body.instruction_first, body.instruction_count,
                        function_.instructions.size()) ||
                !within(body.edge_first, body.edge_count, function_.edges.size()) ||
                !within(body.operand_first, body.operand_count, function_.operands.size()))
                says(body.address, "a block reaches past the function's arrays");
        }
        for (const auto& each : function_.instructions)
            if (!within(each.operand_first, each.operand_count, function_.operands.size()) ||
                (each.result_count &&
                 !within(each.result, each.result_count, function_.values.size())))
                says(each.address, "an instruction reaches past the function's arrays");
        for (const auto& each : function_.edges) {
            if (!within(each.argument_first, each.argument_count, function_.operands.size()))
                says(function_.address, "an edge reaches past the function's arrays");
            if (each.to >= function_.blocks.size())
                says(function_.address,
                     std::format("an edge leads to block {}, which is not there", each.to));
        }
        for (const auto value : function_.operands)
            if (value >= function_.values.size())
                says(function_.address, std::format("value {} is not there", value));
        return problems_.size() == before;
    }

    void number_tree() {
        const auto count = function_.blocks.size();
        std::vector<std::vector<Block>> children(count);
        for (Block at = 1; at < count; ++at)
            if (over_[at] != kNone)
                children[over_[at]].push_back(at);
        entered_.assign(count, 0), left_.assign(count, 0);
        std::uint32_t clock = 0;
        std::vector<std::pair<Block, std::size_t>> way{{0, 0}};
        entered_[0] = clock++;
        while (!way.empty()) {
            auto& [at, next] = way.back();
            if (next == children[at].size()) {
                left_[at] = clock++;
                way.pop_back();
                continue;
            }
            const auto child = children[at][next++];
            entered_[child] = clock++;
            way.push_back({child, 0});
        }
    }
    bool dominates(Block one, Block other) const {
        return entered_[one] <= entered_[other] && left_[other] <= left_[one];
    }

    void gives(Block at) {
        const auto& body = function_.blocks[at];
        const auto give = [&](Value first, std::uint32_t count, std::uint32_t place,
                              std::uint64_t address) {
            for (auto value = first; value < first + count; ++value) {
                if (given_[value].first != kNone)
                    says(address, std::format("%{} is given twice", value));
                given_[value] = {at, place};
            }
        };
        if (body.parameter_count)
            give(body.parameter, body.parameter_count, 0, body.address);
        std::uint32_t place = 1;
        for (const auto& each : function_.instructions_of(body)) {
            if (each.result_count)
                give(each.result, each.result_count, place, each.address);
            ++place;
        }
    }

    // Whether every way to (block, place) has been through where the value is given.
    void uses(Value value, Block at, std::uint32_t place, std::uint64_t address) {
        const auto [where, when] = given_[value];
        if (where == kNone)
            return says(address, std::format("%{} is given nowhere", value));
        if (where == at) {
            if (when >= place)
                says(address, std::format("%{} is used before it is given", value));
            return;
        }
        if (over_[at] == kNone)
            return;  // never reached: nothing is used there
        if (over_[where] == kNone || !dominates(where, at))
            says(address, std::format("%{} is not given on every way here", value));
    }

    std::span<const Type> types(Value first, std::uint32_t count) const {
        return count ? std::span(function_.values).subspan(first, count) : std::span<const Type>{};
    }
    bool fits(std::span<const Type> these, std::span<const Type> those) const {
        return std::ranges::equal(these, those);
    }
    bool fits(std::span<const Value> values, std::span<const Type> wanted) const {
        return std::ranges::equal(values, wanted, {},
                                  [&](Value value) { return function_.values[value]; });
    }

    void looks(Block at) {
        const auto& body = function_.blocks[at];
        std::uint32_t place = 1;
        for (const auto& each : function_.instructions_of(body)) {
            for (const auto value : function_.operands_of(each))
                uses(value, at, place, each.address);
            if (const auto wrong = wrong_with(each); !wrong.empty())
                says(each.address, std::format("{}: {}", name_of(each.op), wrong));
            ++place;
        }
        if (body.on != kNone) {
            if (body.on >= function_.values.size())
                return says(body.address, "what a block's end asks is not there");
            uses(body.on, at, place, body.address);
        }
        for (const auto value : function_.operands_of(body))
            uses(value, at, place, body.address);
        for (const auto& each : function_.edges_of(body)) {
            for (const auto value : function_.arguments_of(each))
                uses(value, at, place, body.address);
            const auto& to = function_.blocks[each.to];
            if (each.to == 0)
                says(body.address, "an edge leads back to where the function begins");
            if (!fits(function_.arguments_of(each), types(to.parameter, to.parameter_count)))
                says(body.address, std::format("block {} is not given what it takes", each.to));
        }
        const auto asks = body.on == kNone ? Type::none : function_.values[body.on];
        switch (body.end) {
            case End::none:
                says(body.address, std::format("block {} does not end", at));
                break;
            case End::jump:
                if (body.edge_count != 1)
                    says(body.address, "a jump has one edge");
                break;
            case End::branch:
                if (body.edge_count != 2 || asks != Type::i32)
                    says(body.address, "a branch has two edges and asks an i32");
                break;
            case End::choose:
                if (body.edge_count < 1 || asks != Type::i32)
                    says(body.address, "a choice has an edge and asks an i32");
                break;
            case End::give:
                if (!fits(function_.operands_of(body), function_.signature.gives))
                    says(body.address, "what is given is not what the function gives");
                break;
            case End::trap:
                break;
        }
    }

    static bool run_within(const Instruction& each, int width) {
        return each.extra > 0 && each.immediate >= 0 && each.immediate + each.extra <= width;
    }
    static bool stored(const Instruction& each) {
        if (integer(each.type))
            return (each.extra == 1 || each.extra == 2 || each.extra == 4 || each.extra == 8) &&
                   each.extra * 8 <= width_of(each.type);
        if (each.type == Type::v128)
            return each.extra == 1 || each.extra == 2 || each.extra == 4 || each.extra == 8 ||
                   each.extra == 16;  // the lowest bytes
        return each.type != Type::none && each.extra * 8 == width_of(each.type);
    }
    static bool lanes(const Instruction& each) {
        return each.extra == 1 || each.extra == 2 || each.extra == 4 || each.extra == 8;
    }

    std::string wrong_with(const Instruction& each) const {
        const auto operands = function_.operands_of(each);
        const auto type_at = [&](std::size_t i) { return function_.values[operands[i]]; };
        const auto takes = [&](std::size_t count) { return operands.size() == count; };
        const auto width = width_of(each.type);
        const auto result = [&] {
            return each.result_count == 1 && function_.values[each.result] == each.type;
        };
        const auto nothing = [&] { return each.result_count == 0; };
        const auto of = [&](std::size_t count, Type type) {
            if (!takes(count))
                return false;
            for (std::size_t i = 0; i < count; ++i)
                if (type_at(i) != type)
                    return false;
            return true;
        };
        // Scalar floating point of its type, or in lanes of a vector.
        const auto floats = [&](std::size_t count) {
            if (floating(each.type))
                return of(count, each.type) && result();
            return each.type == Type::v128 && (each.extra == 4 || each.extra == 8) &&
                   of(count, Type::v128) && result();
        };
        switch (each.op) {
            case Op::constant:
                return takes(0) && result() && each.type != Type::none && each.type != Type::v128
                           ? ""
                           : "no operand, a type";
            case Op::place:
                return takes(0) && result() && each.type == Type::i64 ? "" : "no operand, an i64";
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
                return result() && integer(each.type) && of(2, each.type)
                           ? ""
                           : "two integers of its type";
            case Op::clz:
            case Op::ctz:
            case Op::byte_swap:
            case Op::bit_reverse:
            case Op::popcount:
                return result() && integer(each.type) && of(1, each.type)
                           ? ""
                           : "an integer of its type";
            case Op::extend_s:
            case Op::extend_u:
                return takes(1) && result() && integer(each.type) && integer(type_at(0)) &&
                               width_of(type_at(0)) <= width && each.immediate > 0 &&
                               each.immediate <= width_of(type_at(0)) && each.immediate < width
                           ? ""
                           : "an integer no wider than its type, and how many bits of it";
            case Op::trunc:
                return takes(1) && result() && each.type == Type::i32 && type_at(0) == Type::i64
                           ? ""
                           : "an i64, to an i32";
            case Op::bits_s:
            case Op::bits_u:
                return result() && integer(each.type) && of(1, each.type) && run_within(each, width)
                           ? ""
                           : "an integer of its type, and a run of bits in it";
            case Op::bits_insert:
                return result() && integer(each.type) && of(2, each.type) && run_within(each, width)
                           ? ""
                           : "two integers of its type, and a run of bits";
            case Op::eq:
            case Op::ne:
            case Op::lt_s:
            case Op::lt_u:
            case Op::le_s:
            case Op::le_u:
            case Op::carry_add:
            case Op::overflow_add:
            case Op::overflow_sub:
                return takes(2) && result() && each.type == Type::i32 && integer(type_at(0)) &&
                               type_at(0) == type_at(1)
                           ? ""
                           : "two integers of one type, to an i32";
            case Op::select:
                return takes(3) && result() && type_at(0) == Type::i32 && type_at(1) == each.type &&
                               type_at(2) == each.type
                           ? ""
                           : "an i32 and two of its type";
            case Op::load:
            case Op::load_s:
                return takes(1) && result() && type_at(0) == Type::i64 && stored(each) &&
                               (each.op == Op::load ||
                                (integer(each.type) && each.extra * 8 < width))
                           ? ""
                           : "an i64 address, and how many bytes";
            case Op::store:
                return takes(2) && nothing() && type_at(0) == Type::i64 &&
                               type_at(1) == each.type && stored(each)
                           ? ""
                           : "an i64 address, what is stored, and how many bytes";
            case Op::atomic_load:
                return takes(1) && result() && type_at(0) == Type::i64 && integer(each.type) &&
                               stored(each) && each.immediate == 0
                           ? ""
                           : "an i64 address of an integer";
            case Op::atomic_store:
                return takes(2) && nothing() && type_at(0) == Type::i64 &&
                               type_at(1) == each.type && integer(each.type) && stored(each) &&
                               each.immediate == 0
                           ? ""
                           : "an i64 address and an integer";
            case Op::atomic_add:
            case Op::atomic_and:
            case Op::atomic_or:
            case Op::atomic_xor:
            case Op::atomic_swap:
                return takes(2) && result() && type_at(0) == Type::i64 && type_at(1) == each.type &&
                               integer(each.type) && stored(each) && each.immediate == 0
                           ? ""
                           : "an i64 address and an integer";
            case Op::atomic_cas:
                return takes(3) && result() && type_at(0) == Type::i64 && type_at(1) == each.type &&
                               type_at(2) == each.type && integer(each.type) && stored(each) &&
                               each.immediate == 0
                           ? ""
                           : "an i64 address and two integers";
            case Op::fence:
                return takes(0) && nothing() ? "" : "nothing";
            case Op::protect:
                return takes(1) && nothing() && type_at(0) == Type::i64 ? "" : "a stack pointer";
            case Op::leave_to:
                return takes(4) && nothing() && of(4, Type::i64)
                           ? ""
                           : "an address, a stack pointer and two words";
            case Op::hold:
                return takes(1) && nothing() &&
                               (type_at(0) == Type::i64 || type_at(0) == Type::v128)
                           ? ""
                           : "an i64 or a vector";
            case Op::held:
                return takes(1) && result() && type_at(0) == Type::i64 &&
                               (each.type == Type::i64 || each.type == Type::v128)
                           ? ""
                           : "a record's address, and an i64 or a vector";
            case Op::unwind:
                return takes(1) && nothing() && type_at(0) == Type::i64 ? "" : "an address";
            case Op::hear:
                return takes(1) && nothing() && type_at(0) == Type::i64 ? "" : "a stack pointer";
            case Op::resumed:
                return takes(0) && result() && each.type == Type::i32 ? "" : "an i32";
            case Op::caught:
                return takes(0) && result() && each.type == Type::i64 &&
                               (each.immediate == 0 || each.immediate == 1)
                           ? ""
                           : "an i64, the first or the second";
            case Op::memory_copy:
            case Op::memory_fill:
                if (!takes(3) || !nothing() || type_at(0) != Type::i64 || type_at(2) != Type::i64)
                    return "two addresses or a byte, and a count";
                return type_at(1) == (each.op == Op::memory_copy ? Type::i64 : Type::i32)
                           ? ""
                           : "an address to copy from, or an i32 to fill with";
            case Op::get:
                return takes(0) && result() && local_takes(each, each.type)
                           ? ""
                           : "a variable there is, of a type it holds";
            case Op::set:
                return takes(1) && nothing() && type_at(0) == each.type &&
                               local_takes(each, each.type)
                           ? ""
                           : "a variable there is, and a value it takes";
            case Op::slot_get:
                return takes(0) && result() && each.immediate >= 0 && each.immediate < word::most
                           ? ""
                           : "a word";
            case Op::slot_set:
                return takes(1) && nothing() && type_at(0) == each.type && each.immediate >= 0 &&
                               each.immediate < word::most
                           ? ""
                           : "a word and its value";
            case Op::call:
                {
                    const auto* const signature = program_.signature_of(each.callee);
                    if (!signature)
                        return std::format("no such function: {} of {} and {} imports", each.callee,
                                           program_.functions.size(), program_.imports.size());
                    return fits(operands, signature->takes) &&
                                   fits(types(each.result, each.result_count), signature->gives)
                               ? ""
                               : "not what the function takes and gives";
                }
            case Op::call_indirect:
                {
                    if (each.callee >= program_.signatures.size())
                        return "no such signature";
                    const auto& signature = program_.signatures[each.callee];
                    return !operands.empty() && type_at(0) == Type::i64 &&
                                   fits(operands.subspan(1), signature.takes) &&
                                   fits(types(each.result, each.result_count), signature.gives)
                               ? ""
                               : "an i64 address, and what the signature takes and gives";
                }
            case Op::f_add:
            case Op::f_sub:
            case Op::f_mul:
            case Op::f_div:
            case Op::f_min:
            case Op::f_max:
                return floats(2) ? "" : "two floats of its type";
            case Op::f_neg:
            case Op::f_abs:
            case Op::f_sqrt:
            case Op::f_ceil:
            case Op::f_floor:
            case Op::f_trunc:
            case Op::f_nearest:
                return floats(1) ? "" : "a float of its type";
            case Op::f_fma:
                return floats(3) ? "" : "three floats of its type";
            case Op::f_eq:
            case Op::f_lt:
            case Op::f_le:
                if (each.type == Type::v128)
                    return floats(2) ? "" : "two vectors, in lanes";
                return takes(2) && result() && each.type == Type::i32 && floating(type_at(0)) &&
                               type_at(0) == type_at(1)
                           ? ""
                           : "two floats of one type, to an i32";
            case Op::convert_s:
            case Op::convert_u:
                if (each.type == Type::v128)
                    return (each.extra == 4 || each.extra == 8) && of(1, Type::v128) && result()
                               ? ""
                               : "a vector";
                return takes(1) && result() && floating(each.type) && integer(type_at(0))
                           ? ""
                           : "an integer, to a float";
            case Op::truncate_s:
            case Op::truncate_u:
                if (each.type == Type::v128)
                    return (each.extra == 4 || each.extra == 8) && of(1, Type::v128) && result()
                               ? ""
                               : "a vector";
                return takes(1) && result() && integer(each.type) && floating(type_at(0))
                           ? ""
                           : "a float, to an integer";
            case Op::f_demote:
                if (each.type == Type::v128)
                    return each.extra == 4 && of(1, Type::v128) && result()
                               ? ""
                               : "a vector, to lanes of 4 bytes";
                return takes(1) && result() && each.type == Type::f32 && type_at(0) == Type::f64
                           ? ""
                           : "an f64, to an f32";
            case Op::f_promote:
                if (each.type == Type::v128)
                    return each.extra == 8 && of(1, Type::v128) && result()
                               ? ""
                               : "a vector, to lanes of 8 bytes";
                return takes(1) && result() && each.type == Type::f64 && type_at(0) == Type::f32
                           ? ""
                           : "an f32, to an f64";
            case Op::bitcast:
                return takes(1) && result() && each.type != type_at(0) &&
                               width_of(each.type) == width_of(type_at(0))
                           ? ""
                           : "another type of the same width";
            case Op::vector:
            case Op::shuffle:
                return takes(each.op == Op::vector ? 0 : 2) && result() &&
                               each.type == Type::v128 &&
                               std::ranges::all_of(operands,
                                                   [&](Value value) {
                                                       return function_.values[value] == Type::v128;
                                                   }) &&
                               each.immediate >= 0 &&
                               static_cast<std::size_t>(each.immediate) < function_.wide.size()
                           ? ""
                           : "vectors, and bytes that are there";
            case Op::splat:
                return takes(1) && result() && each.type == Type::v128 && lanes(each) &&
                               type_at(0) == (each.extra == 8 ? Type::i64 : Type::i32)
                           ? ""
                           : "an integer as wide as a lane, to a vector";
            case Op::lane:
            case Op::lane_s:
                return takes(1) && result() && type_at(0) == Type::v128 && lanes(each) &&
                               each.type == (each.extra == 8 ? Type::i64 : Type::i32) &&
                               each.immediate >= 0 && each.immediate < 16 / each.extra
                           ? ""
                           : "a vector, and a lane it has";
            case Op::replace:
                return takes(2) && result() && each.type == Type::v128 &&
                               type_at(0) == Type::v128 && lanes(each) &&
                               type_at(1) == (each.extra == 8 ? Type::i64 : Type::i32) &&
                               each.immediate >= 0 && each.immediate < 16 / each.extra
                           ? ""
                           : "a vector, an integer, and a lane it has";
            case Op::pick:
            case Op::vector_and:
            case Op::vector_or:
            case Op::vector_xor:
            case Op::vector_andnot:
                return result() && each.type == Type::v128 && of(2, Type::v128) ? ""
                                                                                : "two vectors";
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
                return result() && each.type == Type::v128 && of(2, Type::v128) && lanes(each)
                           ? ""
                           : "two vectors, in lanes";
            case Op::lanes_add_sat_s:
            case Op::lanes_add_sat_u:
            case Op::lanes_sub_sat_s:
            case Op::lanes_sub_sat_u:
            case Op::lanes_avg_u:
                return result() && each.type == Type::v128 && of(2, Type::v128) &&
                               (each.extra == 1 || each.extra == 2)
                           ? ""
                           : "two vectors, in lanes of 1 or 2 bytes";
            case Op::lanes_q15:
                return result() && each.type == Type::v128 && of(2, Type::v128) && each.extra == 2
                           ? ""
                           : "two vectors, in lanes of 2 bytes";
            case Op::aes_sub:
            case Op::aes_unsub:
                return result() && each.type == Type::v128 && of(1, Type::v128) ? "" : "a vector";
            case Op::carryless:
                return result() && each.type == Type::v128 && of(2, Type::i64)
                           ? ""
                           : "two i64, to a vector";
            case Op::crc:
                return takes(2) && result() && each.type == Type::i32 && type_at(0) == Type::i32 &&
                               type_at(1) == Type::i64 &&
                               (each.extra == 1 || each.extra == 2 || each.extra == 4 ||
                                each.extra == 8)
                           ? ""
                           : "an i32, an i64, and how many bytes of it";
            case Op::lanes_dot:
                return result() && each.type == Type::v128 && of(2, Type::v128) && each.extra == 4
                           ? ""
                           : "two vectors, to lanes of 4 bytes";
            case Op::lanes_shl:
            case Op::lanes_shr_s:
            case Op::lanes_shr_u:
                return takes(2) && result() && each.type == Type::v128 &&
                               type_at(0) == Type::v128 && type_at(1) == Type::i32 && lanes(each)
                           ? ""
                           : "a vector and an i32";
            case Op::lanes_neg:
            case Op::lanes_abs:
                return result() && each.type == Type::v128 && of(1, Type::v128) && lanes(each)
                           ? ""
                           : "a vector, in lanes";
            case Op::lanes_popcount:
                return result() && each.type == Type::v128 && of(1, Type::v128) && each.extra == 1
                           ? ""
                           : "a vector of bytes";
            case Op::vector_not:
                return result() && each.type == Type::v128 && of(1, Type::v128) ? "" : "a vector";
            case Op::bit_select:
                return result() && each.type == Type::v128 && of(3, Type::v128) ? ""
                                                                                : "three vectors";
            case Op::widen_low_s:
            case Op::widen_low_u:
            case Op::widen_high_s:
            case Op::widen_high_u:
                return result() && each.type == Type::v128 && of(1, Type::v128) &&
                               (each.extra == 2 || each.extra == 4 || each.extra == 8)
                           ? ""
                           : "a vector, to lanes of 2, 4 or 8 bytes";
            case Op::narrow:
            case Op::narrow_s:
            case Op::narrow_u:
                return result() && each.type == Type::v128 && of(2, Type::v128) &&
                               (each.extra == 2 || each.extra == 4 || each.extra == 8)
                           ? ""
                           : "two vectors, of lanes of 2, 4 or 8 bytes";
            case Op::count_:
                break;
        }
        return "no such operation";
    }

    // A variable of i64 takes and gives an i32 too: its lower half.
    bool local_takes(const Instruction& each, Type type) const {
        if (each.immediate < 0 ||
            static_cast<std::size_t>(each.immediate) >= function_.locals.size())
            return false;
        const auto local = function_.locals[static_cast<std::size_t>(each.immediate)];
        return local == type || (local == Type::i64 && type == Type::i32);
    }

    const Module& program_;
    const Function& function_;
    std::vector<Problem>& problems_;
    std::vector<Block> over_;
    std::vector<std::uint32_t> entered_, left_;
    std::vector<std::pair<Block, std::uint32_t>>
        given_;  // where each value is given, and at which place there
};

}  // namespace

std::vector<Problem> verify(const Module& program, const Function& function) {
    std::vector<Problem> problems;
    Verifier{program, function, problems}.look();
    return problems;
}

std::vector<Problem> verify(const Module& program) {
    std::vector<Problem> problems;
    for (const auto& function : program.functions)
        Verifier{program, function, problems}.look();
    for (const auto& [address, function] : program.callable)
        if (function >= program.functions.size() + program.imports.size())
            problems.push_back({{}, address, "a callable address is no function's"});
    for (const auto& each : program.exports)
        if (each.function >= program.functions.size())
            problems.push_back({each.name, 0, "an export is no function of the module's"});
    return problems;
}

}  // namespace okbc::ir
