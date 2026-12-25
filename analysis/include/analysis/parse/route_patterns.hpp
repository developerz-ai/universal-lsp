// The patterns of a facts query that find routes, kept out of the query every
// file is run through. They start at every call and every annotation, and cost a
// tenth of an extraction in a repository with no route; as a query of their own
// they are compiled when a file first needs them, and run on the files whose
// text can hold one.
//
// Which those are, each pattern says: `(#set! route.text "get|post ('/ (\"/")`,
// one of the words, then one of the tails. Blanks and comments between a
// tail's characters are skipped in the source; without tails the word is
// enough. What a word
// starts with narrows it: `@GET` and `[get` come right after that character,
// `@.get` in a decorator (`@app.get`), `!get` after no dot, `~outer` ends a
// longer word. A pattern that says nothing is run on every file.
//
// An installed plugin's costs 6 to 50 ms to compile, once, so what sets it off matters
// more than what it costs on a file: `client.get("/health")` in a test must not.
#ifndef ULSP_ANALYSIS_PARSE_ROUTE_PATTERNS_HPP
#define ULSP_ANALYSIS_PARSE_ROUTE_PATTERNS_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::parse {

class RouteText {
public:
    /// What patterns say of the text they need (the value of `route.text`).
    void need(std::string_view spec);

    /// A pattern that says nothing.
    void need_all() { always_ = true; }

    /// One of the patterns may match in `source`. Linear, and stops at the first.
    bool found_in(std::string_view source) const;

private:
    /// Where a word has to stand.
    enum class Place : std::uint8_t { anywhere, after, decorator, no_member, ending };

    struct Word {
        std::string text;
        Place place = Place::anywhere;
        char before = '\0'; // Place::after: this character
        std::vector<std::string> tails;
    };

    /// `decorated`: the word follows a dot in a chain that starts at `@`.
    static bool stands(std::string_view source, std::size_t start, const Word& word,
                       bool decorated);
    static bool follows(std::string_view source, std::size_t at, const Word& word);

    /// By the character a word ends with: most words of a file are compared with none.
    std::array<std::vector<Word>, 256> words_;
    bool always_ = false;
};

struct RouteSplit {
    std::string rest;   // the query without the patterns of routes
    std::string routes; // those, in their order
    RouteText text;
};

/// Divides the top-level patterns of `query` by whether they capture
/// `@definition.route` or `@route.*`. Text this does not read as a sequence of
/// patterns is left whole in `rest`: undivided is slower, never wrong.
RouteSplit split_route_patterns(std::string_view query);

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_ROUTE_PATTERNS_HPP
