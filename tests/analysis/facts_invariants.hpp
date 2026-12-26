// What every FileFacts must satisfy whatever the text was: the invariants the
// robustness suite checks after each extraction.
#ifndef ULSP_TESTS_ANALYSIS_FACTS_INVARIANTS_HPP
#define ULSP_TESTS_ANALYSIS_FACTS_INVARIANTS_HPP

#include "analysis/extract/facts_dump.hpp"
#include "analysis/extract/file_facts.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace ulsp::analysis::test {

/// Well-formed UTF-8 as Unicode defines it: every sequence the shortest
/// encoding of a scalar value. Not a surrogate (ED A0 80), not an overlong form
/// (C0 80, E0 80 80, F0 80 80 80), nothing above U+10FFFF (F4 90 80 80).
inline bool valid_utf8(std::string_view s) {
    for (std::size_t i = 0; i < s.size();) {
        const auto lead = static_cast<unsigned char>(s[i]);
        const std::size_t length = lead < 0x80   ? 1
                                   : lead < 0xC2 ? 0
                                   : lead < 0xE0 ? 2
                                   : lead < 0xF0 ? 3
                                   : lead < 0xF5 ? 4
                                                 : 0;
        if (length == 0 || i + length > s.size()) {
            return false;
        }
        std::uint32_t scalar = length == 1 ? lead : lead & (0xFFU >> (length + 1));
        for (std::size_t k = 1; k < length; ++k) {
            const auto next = static_cast<unsigned char>(s[i + k]);
            if ((next & 0xC0U) != 0x80U) {
                return false;
            }
            scalar = (scalar << 6U) | (next & 0x3FU);
        }
        const std::uint32_t smallest = length == 2   ? 0x80U
                                       : length == 3 ? 0x800U
                                       : length == 4 ? 0x10000U
                                                     : 0U;
        if (scalar < smallest || scalar > 0x10FFFF || (scalar >= 0xD800 && scalar <= 0xDFFF)) {
            return false;
        }
        i += length;
    }
    return true;
}

struct FactsChecker {
    const extract::FileFacts& f;
    std::string_view text;
    bool text_is_utf8;

    void span(extract::Span s, const char* what) const {
        EXPECT_LE(s.begin, s.end) << what;
        EXPECT_LE(s.end, text.size()) << what;
    }

    void range(const extract::Range& r, const char* what) const {
        span(r.bytes, what);
        EXPECT_LE(r.start_line, r.end_line) << what;
    }

    void str(extract::StrRef s, const char* what) const {
        ASSERT_LE(std::size_t{s.offset} + s.length, f.strings.size()) << what;
        if (text_is_utf8) {
            // Cutting a name out of UTF-8 text between two bytes of one
            // character is how a server panics on an emoji.
            EXPECT_TRUE(valid_utf8(f.str(s))) << what << ": '" << f.str(s) << "'";
        }
    }

    void row(std::uint32_t r, std::size_t rows, const char* what) const {
        EXPECT_TRUE(r == extract::kNone || r < rows) << what << " " << r << " of " << rows;
    }

    void all() const {
        // A column only some languages fill is absent or has a cell per row: the
        // cache refuses anything between.
        for (const auto rows :
             {f.defs.block.size(), f.defs.parameters.size(), f.defs.receiver.size()}) {
            EXPECT_TRUE(rows == 0 || rows == f.defs.size()) << rows << " of " << f.defs.size();
        }
        for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
            range(f.defs.range[d], "def range");
            range(f.defs.name_range[d], "def name range");
            span(f.defs.signature[d], "def signature");
            span(f.defs.doc[d], "def doc");
            str(f.defs.name[d], "def name");
            str(f.defs.qualified_name[d], "def qualified name");
            // The outline points backwards: a cycle here hangs every walk up it.
            EXPECT_TRUE(f.defs.parent[d] == extract::kNone || f.defs.parent[d] < d) << "def parent";
        }
        for (std::uint32_t r = 0; r < f.refs.size(); ++r) {
            range(f.refs.range[r], "ref range");
            str(f.refs.name[r], "ref name");
            str(f.refs.receiver[r], "ref receiver");
            row(f.refs.enclosing[r], f.defs.size(), "ref enclosing");
        }
        for (std::uint32_t p = 0; p < f.params.size(); ++p) {
            span(f.params.span[p], "parameter span");
            str(f.params.name[p], "parameter name");
            row(f.params.owner[p], f.defs.size(), "parameter owner");
        }
        for (std::uint32_t i = 0; i < f.imports.size(); ++i) {
            range(f.imports.range[i], "import range");
            str(f.imports.spec[i], "import spec");
            EXPECT_LE(std::size_t{f.imports.first_bound[i]} + f.imports.bound_count[i],
                      f.imports.bound_names.size())
                << "import bound names";
        }
        for (const auto name : f.imports.bound_names) {
            str(name, "import bound name");
        }
        for (std::uint32_t b = 0; b < f.bindings.size(); ++b) {
            str(f.bindings.name[b], "binding name");
            str(f.bindings.type[b], "binding type");
            row(f.bindings.scope[b], f.defs.size(), "binding scope");
        }
        for (std::uint32_t t = 0; t < f.tests.kind.size(); ++t) {
            range(f.tests.range[t], "test range");
            str(f.tests.name[t], "test name");
            row(f.tests.def[t], f.defs.size(), "test def");
        }
        for (std::uint32_t l = 0; l < f.literals.label.size(); ++l) {
            range(f.literals.range[l], "literal range");
            str(f.literals.value[l], "literal value");
        }
        for (std::uint32_t g = 0; g < f.given->size(); ++g) {
            const auto text_of = f.given->text[g];
            const auto outer = f.given->outer[g];
            span(text_of, "macro call");
            str(f.given->macro[g], "macro call's macro");
            EXPECT_TRUE(g == 0 || f.given->text[g - 1].begin < text_of.begin) << "macro calls";
            EXPECT_TRUE(outer == extract::kNone ||
                        (outer < g && f.given->text[outer].end >= text_of.end))
                << "macro call around";
        }
        // What a file says about itself is no bigger than a multiple of the
        // file: a name or a receiver that grows with the nesting it is in
        // makes 400 MB of facts out of a 280 KB file.
        EXPECT_LE(f.memory_bytes(), 128 * text.size() + (std::size_t{1} << 16))
            << "facts of " << f.memory_bytes() << " bytes for " << text.size() << " of text";
        // The dump reads the text through every span: out of bounds, it faults
        // under the sanitizers even where no check above names the column.
        (void)extract::dump(f, text);
    }
};

/// Every range inside `text`, every string inside the table (and valid UTF-8
/// when `text` is), every row index backwards or absent, no more facts than a
/// multiple of the text.
inline void expect_well_formed(const extract::FileFacts& facts, std::string_view text) {
    const FactsChecker checker{facts, text, valid_utf8(text)};
    checker.all();
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_FACTS_INVARIANTS_HPP
