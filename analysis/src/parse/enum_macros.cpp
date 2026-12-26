#include "analysis/parse/enum_macros.hpp"

#include "c_tokens.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>

namespace ulsp::analysis::parse {
namespace {

constexpr auto kEnums =
    std::to_array<Text>({"CF_CLOSED_ENUM", "CF_ENUM", "CF_ERROR_ENUM", "CF_OPTIONS",
                         "NS_CLOSED_ENUM", "NS_ENUM", "NS_ERROR_ENUM", "NS_OPTIONS"});
static_assert(std::ranges::is_sorted(kEnums), "searched by halves");

/// Those of the first argument's words that name no type of a file.
constexpr auto kBuiltin =
    std::to_array<Text>({"char", "int", "long", "short", "signed", "unsigned"});
static_assert(std::ranges::is_sorted(kBuiltin), "searched by halves");

using Kind = MacroSpan::Kind;

class Scan {
public:
    explicit Scan(Text source) : tokens_(source) { step(); }

    std::vector<MacroSpan> run() {
        while (!now_.text.empty()) {
            if (now_.word && std::ranges::binary_search(kEnums, now_.text)) {
                enumeration();
            } else {
                step();
            }
        }
        return std::move(out_);
    }

private:
    void step() {
        previous_ = now_;
        now_ = tokens_.next();
    }

    /// `(NSInteger, State)`.
    struct Arguments {
        Token open;
        Token type; // the first of its argument
        bool one_word = true;
        std::optional<Token> name; // none: `NS_ENUM(NSInteger) { ... };`
        Token close;
    };

    /// Those that start at the token looked at, and are a macro's of an enum.
    std::optional<Arguments> arguments() {
        if (now_.text != "(") {
            return std::nullopt;
        }
        Arguments out{.open = now_, .type = {}, .name = {}, .close = {}};
        step();
        out.type = now_;
        if (!out.type.word) {
            return std::nullopt;
        }
        // `__typeof__(sizeof(struct { int x[2]; }))` is a type too.
        int braces = 0;
        for (int depth = 0; depth > 0 || (now_.text != "," && now_.text != ")"); step()) {
            if (now_.text.empty() || now_.text == "typedef" || (now_.text == ";" && braces == 0)) {
                return std::nullopt; // it is not finished: the next one may be
            }
            out.one_word = now_.at == out.type.at;
            const auto one = [&](Text open, Text close) {
                return now_.text == open ? 1 : now_.text == close ? -1 : 0;
            };
            braces += one("{", "}");
            depth += one("(", ")") + one("[", "]") + one("{", "}");
        }
        if (now_.text == ",") {
            step();
            out.name = now_;
            if (!now_.word) {
                return std::nullopt;
            }
            step();
        }
        out.close = now_;
        if (now_.text != ")") {
            return std::nullopt;
        }
        step();
        return now_.text == "{" ? std::optional(out) : std::nullopt;
    }

    void add(std::uint32_t begin, std::uint32_t end, Kind kind) {
        if (begin < end) {
            out_.push_back({begin, end, kind});
        }
    }

    /// From the macro on, past the enum it is of.
    void enumeration() {
        const auto macro = now_;
        const auto before = previous_;
        step();
        const auto said = arguments();
        if (!said) {
            return;
        }
        // With no name the macro stands for `enum` alone, whatever is around it.
        const bool defined = said->name && before.text == "typedef";
        if (defined) {
            add(before.at.begin, before.at.end, Kind::enum_);
        }
        add(macro.at.begin, macro.at.end, defined ? Kind::word : Kind::enum_);
        // `NS_ERROR_ENUM(ShopErrorDomain, ShopError)`: a variable's name.
        const bool type = said->one_word && !macro.text.ends_with("_ERROR_ENUM") &&
                          !std::ranges::binary_search(kBuiltin, said->type.text);
        add(said->open.at.begin, said->type.at.begin, Kind::text);
        if (type) {
            add(said->type.at.begin, said->type.at.end, Kind::word);
        }
        const auto rest = type ? said->type.at.end : said->type.at.begin;
        if (said->name) {
            add(rest, said->name->at.begin, Kind::text);
            add(said->name->at.end, said->close.at.end, Kind::text);
        } else {
            add(rest, said->close.at.end, Kind::text);
        }
        body();
        if (said->name && now_.text == "}") {
            step();
            behind();
        }
    }

    /// The macros behind the body, when they are all there is up to the `;`.
    void behind() {
        const auto kept = out_.size();
        macros();
        if (now_.text != ";") {
            out_.resize(kept);
        }
    }

    void macros() {
        while (capitals(now_)) {
            macro();
        }
    }

    /// `API_AVAILABLE(ios(11.0))`, or a word alone.
    void macro() {
        add(now_.at.begin, now_.at.end, Kind::word);
        step();
        if (now_.text != "(") {
            return;
        }
        const auto begin = now_.at.begin;
        auto end = now_.at.end;
        for (int depth = 0; !ends(now_.text); step()) {
            depth += now_.text == "(" ? 1 : now_.text == ")" ? -1 : 0;
            end = now_.at.end;
            if (depth == 0) {
                step();
                break;
            }
        }
        add(begin, end, Kind::text);
    }

    static bool ends(Text token) {
        return token.empty() || token == ";" || token == "{" || token == "}";
    }

    /// From the `{` to its `}`: what stands behind the name or the value of each member, and
    /// is no part of either.
    void body() {
        step();
        for (int depth = 0; !now_.text.empty() && now_.text != ";";) {
            if (depth == 0 && now_.text == "}") {
                return;
            }
            const auto last = previous_.text;
            const bool behind_a_value =
                previous_.word || last == "\"" || (last.front() >= '0' && last.front() <= '9');
            if (depth == 0 && behind_a_value && capitals(now_)) {
                macros();
                continue;
            }
            depth += now_.text == "(" || now_.text == "{"   ? 1
                     : now_.text == ")" || now_.text == "}" ? -1
                                                            : 0;
            step();
        }
    }

    Tokens tokens_;
    Token now_;
    Token previous_;
    std::vector<MacroSpan> out_;
};

} // namespace

std::vector<MacroSpan> enum_macros(std::string_view source) {
    // Nearly every file has none, and is asked at each parse.
    if (source.find("_ENUM") == Text::npos && source.find("_OPTIONS") == Text::npos) {
        return {};
    }
    return Scan(source).run();
}

} // namespace ulsp::analysis::parse
