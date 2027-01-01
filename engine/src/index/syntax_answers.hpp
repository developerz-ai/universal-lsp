// What the syntax of one text said of the places a scan asked about (index/name_syntax.hpp).
// A tree is 20 to 60 times its text, and a name everybody uses stands in hundreds of files: to
// keep those trees takes 47 MiB for one name here. Of each a scan wants a few places, 200 B each.
#ifndef ULSP_ENGINE_SRC_INDEX_SYNTAX_ANSWERS_HPP
#define ULSP_ENGINE_SRC_INDEX_SYNTAX_ANSWERS_HPP

#include <atomic>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace ulsp::analysis::parse {
class Language;
} // namespace ulsp::analysis::parse

namespace ulsp::indexer {

struct NamePlace {
    enum class Kind : std::uint8_t {
        /// In a comment, in the prose of a string, or the language's own keyword.
        text,
        /// A string that is the name, or a dotted path ending in it: `"app.tasks.run"`.
        quoted,
        /// Another name that only contains this one: `my-run`, `run?`.
        other_name,
        /// A parameter or variable a function around it declares.
        local,
        /// `x.run`, `x->run`: `receiver` is what `x` is.
        member,
        /// `x::run`.
        path,
        /// `{ run: 1 }`, `.run = 1`, `<run>`: a member with no receiver to read. Of C#'s
        /// `new Till { run = 1 }` it is the type.
        key,
        /// `f(run = 1)`: names a parameter of the call, or a member of what it makes;
        /// `receiver` is what is called.
        label,
        /// Any other code, and code no tree describes (a macro's body).
        plain,
    };

    Kind kind = Kind::plain;
    /// What stands before the accessor (`member`, `path`), as written, when it
    /// is a chain of names; `?` for any other expression. Of a name that a pattern takes out of a
    /// variable, a kind that has none, that variable: `m` of `const { run } = m`.
    std::string_view receiver;
    /// A shorthand (`{ run }`, `const { run } = x`): a plain name and a key in one.
    bool shorthand = false;
    /// A shorthand that takes a value apart (`const { run } = x`), not one that builds it.
    bool pattern = false;
    /// C#'s `new { run }` and `new { till.run }`: a name that is read, and that of the member that
    /// has the value. Where what is read begins.
    std::optional<std::uint32_t> projected{};
    /// A bare name among what Rust's or C's macro is given, or a function of C, which reads the
    /// same and is the `receiver` then: what a macro makes of a name no tree says.
    bool given = false;
    /// Where the variable of a `local` is declared.
    std::uint32_t declared = 0;
    /// Beside a module the statement loads: `const { run } = await import('./run')`,
    /// `import('./run').then((m) => m.run())`.
    bool loaded = false;
    /// The language around it: a template's script, not the template. Null when no
    /// tree describes the place.
    const analysis::parse::Language* language = nullptr;
};

/// What the grammar calls the innermost node around a place and the one above it, and the
/// language that is; empty where no tree describes the place.
struct SyntaxNode {
    std::string_view type;
    std::string_view above;
    std::string_view language;
};

/// The attribute of a page's markup that a place is in: its name as written (`@click`), and
/// whether the place is in its value. "" for none.
struct SyntaxAttribute {
    std::string_view name;
    bool value = false;
};

/// A scope of a text; every file scope of one language is one, a page's scripts share it.
struct SyntaxScope {
    const analysis::parse::Language* file = nullptr; // whose file scope; else:
    std::uint32_t tree = 0;                          // among SyntaxText::trees()
    std::uint32_t scope = 0;

    friend bool operator==(const SyntaxScope&, const SyntaxScope&) = default;
};

/// Thread-safe. The languages must outlive it, the text need not. Once the answers would take
/// more than `most` bytes there are none, now and later: a text with a hundred thousand places of
/// one name is parsed for them each time all the same.
class SyntaxAnswers {
public:
    explicit SyntaxAnswers(std::size_t most) : most_(most) {}

    struct Question {
        enum class Kind : std::uint8_t { place, node, attribute, scope, exported, declares };
        Kind kind = Kind::place;
        std::uint32_t begin = 0;
        std::uint32_t end = 0;
        std::string name{}; // of `declares`, which is about no place

        friend auto operator<=>(const Question&, const Question&) = default;
    };

    using Answer = std::variant<NamePlace, SyntaxNode, SyntaxAttribute, std::optional<SyntaxScope>,
                                std::optional<std::string>, bool>;

    /// What was said to `question`, as said of `text`, which must hold what it did then.
    std::optional<Answer> find(const Question& question, std::string_view text) const;

    /// `answer` borrows from `text`, or from what lives as long as its language.
    void add(Question question, Answer answer, std::string_view text);

    /// Something was asked of a place that begins at `begin`.
    bool knows(std::uint32_t begin) const;

    std::size_t bytes() const noexcept { return bytes_.load(); }

private:
    struct Said {
        Answer answer;
        /// Where in the text the view in `answer` begins; nothing where it is not of the text.
        std::optional<std::uint32_t> at;
    };

    std::size_t most_;
    mutable std::mutex mutex_;
    bool too_many_ = false;
    std::map<Question, Said> said_;
    std::atomic<std::size_t> bytes_{0};
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SYNTAX_ANSWERS_HPP
