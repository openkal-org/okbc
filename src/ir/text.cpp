// okir written out and read back: what tests are written in and what a person looks at. One line a
// thing:
//
//   signature 0 (i64) -> (i32)
//   import @kal_exit (i32) -> ()
//   data 0x1000 "68656c6c6f"
//   callable 0x2f10 @step
//   func @step 0x2f10 (i64, i32) -> (i32) {
//   b0(%0: i64, %1: i32):
//       %2 = load i32 1 %0 + 4                    ; 0x2f14
//       %3 = add i32 %1, %2
//       %4 = lt.u i32 %3, %1
//       branch %4 b1(%3), b2()
//   ...
//   }
module okbc.ir;

import std;

namespace okbc::ir {

namespace {

std::string list(std::span<const Type> types) {
    std::string out = "(";
    for (std::size_t i = 0; i < types.size(); ++i)
        out += std::format("{}{}", i ? ", " : "", name_of(types[i]));
    return out + ")";
}
std::string list(const Signature& signature) {
    return list(signature.takes) + " -> " + list(signature.gives);
}
std::string list(std::span<const Value> values) {
    std::string out;
    for (std::size_t i = 0; i < values.size(); ++i)
        out += std::format("{}%{}", i ? ", " : "", values[i]);
    return out;
}
std::string called(const Module& program, std::uint32_t callee) {
    if (callee < program.functions.size())
        return "@" + program.functions[callee].name;
    const auto at = callee - program.functions.size();
    return at < program.imports.size() ? "@" + program.imports[at].name
                                       : std::format("@?{}", callee);
}

// The operations that are written with the size of what they work on: a count of bytes, or of bytes
// a lane.
bool sized(Op op, Type type) {
    switch (op) {
        case Op::load:
        case Op::load_s:
        case Op::store:
        case Op::atomic_load:
        case Op::atomic_store:
        case Op::atomic_add:
        case Op::atomic_and:
        case Op::atomic_or:
        case Op::atomic_xor:
        case Op::atomic_swap:
        case Op::atomic_cas:
        case Op::splat:
        case Op::lane:
        case Op::lane_s:
        case Op::replace:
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
        case Op::lanes_shl:
        case Op::lanes_shr_s:
        case Op::lanes_shr_u:
        case Op::lanes_neg:
        case Op::lanes_abs:
        case Op::lanes_popcount:
        case Op::lanes_add_sat_s:
        case Op::lanes_add_sat_u:
        case Op::lanes_sub_sat_s:
        case Op::lanes_sub_sat_u:
        case Op::lanes_avg_u:
        case Op::lanes_q15:
        case Op::lanes_dot:
        case Op::crc:
        case Op::widen_low_s:
        case Op::widen_low_u:
        case Op::widen_high_s:
        case Op::widen_high_u:
        case Op::narrow:
        case Op::narrow_s:
        case Op::narrow_u:
            return true;
        // Of a vector, the floating-point operations go lane by lane.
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
        case Op::f_eq:
        case Op::f_lt:
        case Op::f_le:
        case Op::f_demote:
        case Op::f_promote:
        case Op::convert_s:
        case Op::convert_u:
        case Op::truncate_s:
        case Op::truncate_u:
            return type == Type::v128;
        default:
            return false;
    }
}
// How many numbers follow an operation's operands: its immediate, and then its extra.
int numbers(Op op) {
    switch (op) {
        case Op::extend_s:
        case Op::extend_u:
        case Op::lane:
        case Op::lane_s:
        case Op::replace:
        case Op::get:
        case Op::set:
        case Op::slot_get:
        case Op::slot_set:
        case Op::crc:
        case Op::caught:
        case Op::hold:
        case Op::held:
        case Op::hear:
            return 1;
        case Op::bits_s:
        case Op::bits_u:
        case Op::bits_insert:
            return 2;
        default:
            return 0;
    }
}

void write(std::string& out, const Function& function, const Instruction& each,
           const Module& program) {
    std::string line;
    if (each.result_count) {
        for (std::uint32_t i = 0; i < each.result_count; ++i)
            line += std::format("{}%{}", i ? ", " : "", each.result + i);
        line += " = ";
    }
    const auto operands = function.operands_of(each);
    line += name_of(each.op);
    switch (each.op) {
        case Op::constant:
        case Op::place:
            line += std::format(" {} {}", name_of(each.type), each.immediate);
            break;
        case Op::load:
        case Op::load_s:
            line += std::format(" {} {} {} + {}", name_of(each.type), each.extra, list(operands),
                                each.immediate);
            break;
        case Op::store:
            line += std::format(" {} {} {} + {}, {}", name_of(each.type), each.extra,
                                list(operands.first(1)), each.immediate, list(operands.subspan(1)));
            break;
        case Op::call:
            line += std::format(" {}({})", called(program, each.callee), list(operands));
            break;
        case Op::call_indirect:
            line += std::format(" {} {}({})", each.callee, list(operands.first(1)),
                                list(operands.subspan(1)));
            break;
        case Op::fence:
            break;
        case Op::vector:
        case Op::shuffle:
            {
                if (!operands.empty())
                    line += " " + list(operands) + ",";
                line += " x";
                if (static_cast<std::size_t>(each.immediate) < function.wide.size())
                    for (const auto byte : function.wide[each.immediate])
                        line += std::format("{:02x}", byte);
                break;
            }
        default:
            line += std::format(" {}", name_of(each.type));
            if (sized(each.op, each.type))
                line += std::format(" {}", each.extra);
            if (!operands.empty())
                line += " " + list(operands);
            if (numbers(each.op) > 0)
                line += std::format("{} {}", operands.empty() ? "" : ",", each.immediate);
            if (numbers(each.op) > 1)
                line += std::format(", {}", each.extra);
    }
    out += each.address ? std::format("    {:<44} ; {:#x}\n", line, each.address)
                        : std::format("    {}\n", line);
}

}  // namespace

std::string print(const Function& function, const Module& program) {
    std::string out = std::format("func @{} {:#x} {} {{\n", function.name, function.address,
                                  list(function.signature));
    if (!function.locals.empty())
        out += std::format("local {}\n", list(std::span<const Type>(function.locals)));
    const auto numbers_of = [&](std::string_view name, const auto& all) {
        if (all.empty())
            return;
        out += name;
        for (std::size_t i = 0; i < all.size(); ++i)
            out += std::format("{} {}", i ? "," : "", all[i]);
        out += "\n";
    };
    numbers_of("resumes", function.resumes);
    numbers_of("kept", function.kept);
    numbers_of("entries", function.entries);
    for (Block at = 0; at < function.blocks.size(); ++at) {
        const auto& body = function.blocks[at];
        out += std::format("b{}(", at);
        for (std::uint32_t i = 0; i < body.parameter_count; ++i)
            out += std::format("{}%{}: {}", i ? ", " : "", body.parameter + i,
                               name_of(function.values[body.parameter + i]));
        out += "):\n";
        for (const auto& each : function.instructions_of(body))
            write(out, function, each, program);
        std::string edges;
        for (const auto& each : function.edges_of(body))
            edges += std::format("{}b{}({})", edges.empty() ? "" : ", ", each.to,
                                 list(function.arguments_of(each)));
        std::string line;
        switch (body.end) {
            case End::none:
                line = "none";
                break;
            case End::jump:
                line = "jump " + edges;
                break;
            case End::branch:
                line = std::format("branch %{} {}", body.on, edges);
                break;
            case End::choose:
                line = std::format("choose %{} {}", body.on, edges);
                break;
            case End::give:
                line = "give " + list(function.operands_of(body));
                break;
            case End::trap:
                line = "trap";
                break;
        }
        while (line.ends_with(' '))
            line.pop_back();
        out += body.address ? std::format("    {:<44} ; {:#x}\n", line, body.address)
                            : std::format("    {}\n", line);
    }
    return out + "}\n";
}

std::string print(const Module& program) {
    std::string out;
    for (std::size_t i = 0; i < program.signatures.size(); ++i)
        out += std::format("signature {} {}\n", i, list(program.signatures[i]));
    for (const auto& each : program.imports)
        out += std::format("import @{} {}\n", each.name, list(each.signature));
    for (const auto& each : program.data) {
        out += std::format("data {:#x} \"", each.address);
        for (const auto byte : each.bytes)
            out += std::format("{:02x}", std::to_integer<int>(byte));
        out += "\"\n";
    }
    for (const auto& [address, function] : program.callable)
        out += std::format("callable {:#x} {}\n", address, called(program, function));
    for (const auto& each : program.exports)
        out += std::format("export {} {}\n", each.name, called(program, each.function));
    for (const auto& each : program.functions)
        out += print(each, program);
    return out;
}

namespace {

class Parser {
public:
    explicit Parser(std::string_view text) : text_{text} {}

    std::expected<Module, Problem> parse() {
        // The names first: a call may be to what is written after it.
        for (std::string_view rest = text_; !rest.empty();) {
            const auto end = rest.find('\n');
            const auto line = rest.substr(0, end);
            for (const auto kind : {std::string_view{"func @"}, std::string_view{"import @"}})
                if (line.starts_with(kind))
                    (kind[0] == 'f' ? functions_ : imports_)
                        .emplace_back(
                            line.substr(kind.size(), line.find(' ', kind.size()) - kind.size()));
            rest = end == rest.npos ? std::string_view{} : rest.substr(end + 1);
        }
        while (skips(), !failed_ && at_ < text_.size())
            thing();
        if (failed_)
            return std::unexpected(Problem{function_.name, line_, what_});
        return std::move(program_);
    }
private:
    void fails(std::string what) {
        if (!failed_)
            what_ = std::format("line {}: {}", line_, what);
        failed_ = true;
        at_ = text_.size();
    }
    // Blanks, ends of lines, and what is said after a `;` (an address there is the instruction's).
    void skips() {
        for (; at_ < text_.size(); ++at_) {
            if (text_[at_] == '\n')
                ++line_;
            else if (text_[at_] == ';') {
                while (at_ < text_.size() && text_[at_] != '\n')
                    ++at_;
                --at_;
            } else if (text_[at_] != ' ' && text_[at_] != '\t')
                return;
        }
    }
    bool is(std::string_view what) {
        skips();
        if (!text_.substr(at_).starts_with(what))
            return false;
        at_ += what.size();
        return true;
    }
    void wants(std::string_view what) {
        if (!is(what))
            fails(std::format("`{}` is wanted", what));
    }
    std::string_view word() {
        skips();
        const auto from = at_;
        while (at_ < text_.size() && (std::isalnum(static_cast<unsigned char>(text_[at_])) ||
                                      std::string_view{"._$?"}.contains(text_[at_])))
            ++at_;
        return text_.substr(from, at_ - from);
    }
    std::int64_t number() {
        skips();
        const bool minus = is("-");
        const auto digits = word();
        const bool hex = digits.starts_with("0x");
        std::uint64_t out = 0;
        const auto part = digits.substr(hex ? 2 : 0);
        const auto [end, wrong] =
            std::from_chars(part.data(), part.data() + part.size(), out, hex ? 16 : 10);
        if (part.empty() || wrong != std::errc{} || end != part.data() + part.size())
            fails("a number is wanted");
        return static_cast<std::int64_t>(minus ? 0 - out : out);
    }
    Type type() {
        const auto name = word();
        for (const auto each : {Type::i32, Type::i64, Type::f32, Type::f64, Type::v128})
            if (name_of(each) == name)
                return each;
        fails("a type is wanted");
        return Type::none;
    }
    std::vector<Type> types() {
        std::vector<Type> out;
        wants("(");
        while (!failed_ && !is(")")) {
            if (!out.empty())
                wants(",");
            out.push_back(type());
        }
        return out;
    }
    Signature signature() {
        Signature out;
        out.takes = types();
        wants("->");
        out.gives = types();
        return out;
    }
    std::uint32_t callee() {
        wants("@");
        const auto name = word();
        if (const auto found = std::ranges::find(functions_, name); found != functions_.end())
            return static_cast<std::uint32_t>(found - functions_.begin());
        if (const auto found = std::ranges::find(imports_, name); found != imports_.end())
            return static_cast<std::uint32_t>(functions_.size() + (found - imports_.begin()));
        fails(std::format("no function is called @{}", name));
        return kNone;
    }
    // A value by its number, which is its place among the function's.
    Value value() {
        wants("%");
        const auto out = number();
        if (out < 0 || out > 0xff'ffff)
            fails("no such value");
        return static_cast<Value>(out);
    }
    void gives(Value value, Type type) {
        if (failed_)
            return;
        if (value >= function_.values.size())
            function_.values.resize(value + 1, Type::none);
        function_.values[value] = type;
    }
    std::pair<std::uint32_t, std::uint32_t> values_until(std::string_view end) {
        std::vector<Value> out;
        while (!failed_ && !is(end)) {
            if (!out.empty())
                wants(",");
            out.push_back(value());
        }
        return keeps(out);
    }
    std::pair<std::uint32_t, std::uint32_t> keeps(std::span<const Value> values) {
        const auto first = static_cast<std::uint32_t>(function_.operands.size());
        function_.operands.insert(function_.operands.end(), values.begin(), values.end());
        return {first, static_cast<std::uint32_t>(values.size())};
    }
    std::uint64_t said_address() {
        // The rest of the line: `; 0x2f14`.
        auto at = at_;
        while (at < text_.size() && text_[at] == ' ')
            ++at;
        if (!text_.substr(at).starts_with("; 0x"))
            return 0;
        std::uint64_t out = 0;
        std::from_chars(text_.data() + at + 4, text_.data() + text_.size(), out, 16);
        return out;
    }

    void thing() {
        const auto what = word();
        if (what == "signature")
            number(), program_.signatures.push_back(signature());
        else if (what == "import") {
            wants("@");
            std::string name{word()};
            auto shape = signature();
            program_.imports.push_back({std::move(name), std::move(shape)});
        } else if (what == "data") {
            Data out{.address = static_cast<std::uint64_t>(number()), .bytes = {}};
            wants("\"");
            const auto digits = word();
            for (std::size_t i = 0; i + 1 < digits.size(); i += 2) {
                unsigned byte = 0;
                std::from_chars(digits.data() + i, digits.data() + i + 2, byte, 16);
                out.bytes.push_back(static_cast<std::byte>(byte));
            }
            wants("\"");
            program_.data.push_back(std::move(out));
        } else if (what == "export") {
            std::string name{word()};
            program_.exports.push_back({std::move(name), callee()});
        } else if (what == "callable") {
            const auto address = static_cast<std::uint64_t>(number());
            program_.callable[address] = callee();
        } else if (what == "func")
            function();
        else
            fails(std::format("`{}` begins nothing", what));
    }

    void function() {
        function_ = {};
        wants("@");
        function_.name = std::string{word()};
        function_.address = static_cast<std::uint64_t>(number());
        function_.signature = signature();
        wants("{");
        if (is("local "))
            function_.locals = types();
        const auto listed = [&](auto& into) {
            do
                into.push_back(
                    static_cast<typename std::remove_reference_t<decltype(into)>::value_type>(
                        number()));
            while (!failed_ && is(","));
        };
        if (is("resumes "))
            listed(function_.resumes);
        if (is("kept "))
            listed(function_.kept);
        if (is("entries "))
            listed(function_.entries);
        while (!failed_ && !is("}"))
            block();
        program_.functions.push_back(std::move(function_));
        function_ = {};
    }

    void block() {
        wants("b");
        if (number() != static_cast<std::int64_t>(function_.blocks.size()))
            return fails("blocks are written in order");
        BlockBody body;
        wants("(");
        while (!failed_ && !is(")")) {
            if (body.parameter_count)
                wants(",");
            const auto each = value();
            wants(":");
            if (!body.parameter_count)
                body.parameter = each;
            else if (each != body.parameter + body.parameter_count)
                fails("a block's parameters follow one another");
            ++body.parameter_count;
            gives(each, type());
        }
        wants(":");
        body.instruction_first = static_cast<std::uint32_t>(function_.instructions.size());
        while (!failed_) {
            skips();
            if (text_.substr(at_).starts_with('%')) {
                const auto first = value();
                std::uint32_t count = 1;
                for (; is(","); ++count)
                    if (value() != first + count)
                        fails("an operation's results follow one another");
                wants("=");
                operation(first, count);
                continue;
            }
            const auto before = at_;
            const auto what = word();
            if (what == name_of(Op::protect) || what == name_of(Op::leave_to) ||
                what == name_of(Op::store) || what == name_of(Op::set) ||
                what == name_of(Op::slot_set) || what == name_of(Op::call) ||
                what == name_of(Op::call_indirect) || what == name_of(Op::atomic_store) ||
                what == name_of(Op::fence) || what == name_of(Op::memory_copy) ||
                what == name_of(Op::memory_fill) || what == name_of(Op::hold) ||
                what == name_of(Op::unwind) || what == name_of(Op::hear)) {
                at_ = before;
                operation(kNone, 0);
                continue;
            }
            ends(body, what);
            break;
        }
        body.instruction_count =
            static_cast<std::uint32_t>(function_.instructions.size()) - body.instruction_first;
        function_.blocks.push_back(body);
    }

    void operation(Value result, std::uint32_t count) {
        Instruction each;
        const auto name = word();
        while (each.op != Op::count_ && name_of(each.op) != name)
            each.op = static_cast<Op>(static_cast<int>(each.op) + 1);
        if (each.op == Op::count_)
            return fails(std::format("no operation is called {}", name));
        each.result = result;
        each.result_count = static_cast<std::uint8_t>(count);
        std::vector<Value> operands;
        switch (each.op) {
            case Op::constant:
            case Op::place:
                each.type = type(), each.immediate = number();
                break;
            case Op::load:
            case Op::load_s:
            case Op::store:
                each.type = type();
                each.extra = static_cast<std::uint8_t>(number());
                operands.push_back(value());
                wants("+");
                each.immediate = number();
                if (each.op == Op::store)
                    wants(","), operands.push_back(value());
                break;
            case Op::call:
            case Op::call_indirect:
                {
                    if (each.op == Op::call)
                        each.callee = callee();
                    else
                        each.callee = static_cast<std::uint32_t>(number()),
                        operands.push_back(value());
                    wants("(");
                    while (!failed_ && !is(")")) {
                        if (operands.size() > (each.op == Op::call ? 0u : 1u))
                            wants(",");
                        operands.push_back(value());
                    }
                    break;
                }
            case Op::vector:
            case Op::shuffle:
                {
                    each.type = Type::v128;
                    if (each.op == Op::shuffle) {
                        operands.push_back(value());
                        wants(",");
                        operands.push_back(value());
                        wants(",");
                    }
                    const auto digits = word();
                    if (digits.size() != 33 || digits[0] != 'x')
                        return fails("16 bytes are wanted");
                    std::array<std::uint8_t, 16> bytes{};
                    for (std::size_t i = 0; i < 16; ++i)
                        std::from_chars(digits.data() + 1 + 2 * i, digits.data() + 3 + 2 * i,
                                        bytes[i], 16);
                    each.immediate = static_cast<std::int64_t>(function_.wide.size());
                    function_.wide.push_back(bytes);
                    break;
                }
            case Op::fence:
                each.type = Type::none;
                break;
            default:
                {
                    each.type = type();
                    if (sized(each.op, each.type))
                        each.extra = static_cast<std::uint8_t>(number());
                    bool more = false;
                    while (!failed_) {
                        skips_blanks();
                        if (!text_.substr(at_).starts_with('%'))
                            break;
                        operands.push_back(value());
                        more = goes_on();
                        if (!more)
                            break;
                    }
                    if (numbers(each.op) > 0) {
                        if (!operands.empty() && !more)
                            fails("a number is wanted");
                        each.immediate = number();
                    }
                    if (numbers(each.op) > 1)
                        wants(","), each.extra = static_cast<std::uint8_t>(number());
                }
        }
        std::tie(each.operand_first, each.operand_count) = keeps(operands);
        each.address = said_address();
        if (count == 1 && each.op != Op::call && each.op != Op::call_indirect)
            gives(result, each.type);
        if (each.op == Op::call || each.op == Op::call_indirect) {
            // What a call gives is its signature's: an import's and a signature's are known, a
            // function's is written with it.
            const auto* const shape =
                each.op == Op::call_indirect
                    ? (each.callee < program_.signatures.size() ? &program_.signatures[each.callee]
                                                                : nullptr)
                    : shape_of(each.callee);
            if (!shape || shape->gives.size() != count)
                return fails("a call's results are not what is given there");
            for (std::uint32_t i = 0; i < count; ++i)
                gives(result + i, shape->gives[i]);
        }
        function_.instructions.push_back(each);
    }
    const Signature* shape_of(std::uint32_t callee) {
        if (callee == kNone)
            return nullptr;
        if (callee >= functions_.size())
            return callee - functions_.size() < program_.imports.size()
                       ? &program_.imports[callee - functions_.size()].signature
                       : nullptr;
        if (const auto found = shapes_.find(callee); found != shapes_.end())
            return &found->second;
        const auto head = std::format("func @{} ", functions_[callee]);
        auto from = text_.starts_with(head) ? 0 : text_.find("\n" + head);
        if (from == text_.npos)
            return nullptr;
        Parser other{text_.substr(from)};
        other.word(), other.wants("@"), other.word(), other.number();
        return &shapes_.emplace(callee, other.signature()).first->second;
    }

    Edge edge() {
        Edge out;
        wants("b");
        out.to = static_cast<Block>(number());
        wants("(");
        std::tie(out.argument_first, out.argument_count) = values_until(")");
        return out;
    }
    void ends(BlockBody& body, std::string_view what) {
        std::vector<Edge> edges;
        if (what == "jump")
            body.end = End::jump, edges.push_back(edge());
        else if (what == "branch" || what == "choose") {
            body.end = what == "branch" ? End::branch : End::choose;
            body.on = value();
            do
                edges.push_back(edge());
            while (!failed_ && goes_on());
        } else if (what == "give") {
            body.end = End::give;
            std::vector<Value> out;
            while (!failed_) {
                skips_blanks();
                if (!text_.substr(at_).starts_with('%'))
                    break;
                out.push_back(value());
                if (!goes_on())
                    break;
            }
            std::tie(body.operand_first, body.operand_count) = keeps(out);
        } else if (what == "trap")
            body.end = End::trap;
        else if (what == "none")
            body.end = End::none;
        else
            return fails(std::format("`{}` is no operation and ends no block", what));
        body.address = said_address();
        body.edge_first = static_cast<std::uint32_t>(function_.edges.size());
        body.edge_count = static_cast<std::uint32_t>(edges.size());
        function_.edges.insert(function_.edges.end(), edges.begin(), edges.end());
    }
    // A comma on this line: what is said after the line's end is not passed over in the search for
    // one.
    bool goes_on() {
        skips_blanks();
        if (at_ >= text_.size() || text_[at_] != ',')
            return false;
        ++at_;
        return true;
    }
    void skips_blanks() {
        while (at_ < text_.size() && text_[at_] == ' ')
            ++at_;
    }

    std::string_view text_;
    std::size_t at_{0}, line_{1};
    bool failed_{false};
    std::string what_;
    Module program_;
    Function function_;
    std::vector<std::string> functions_, imports_;
    std::map<std::uint32_t, Signature> shapes_;
};

}  // namespace

std::expected<Module, Problem> parse(std::string_view text) {
    return Parser{text}.parse();
}

}  // namespace okbc::ir
