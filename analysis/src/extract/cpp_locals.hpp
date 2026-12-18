// The names a C++ file declares that are no definition rows, and what its
// references and call arguments make of them.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CPP_LOCALS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CPP_LOCALS_HPP

#include "analysis/extract/file_facts.hpp"
#include "interner.hpp"

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// Recognize floating literals without guessing target-dependent types.
std::string_view floating_literal_type(std::string_view text);

/// Scopes nest, so the scopes of one name form a tree: a place is in the last
/// one that opens before it, or in one around that. Reading a name costs a
/// binary search and the nesting, however often the file declares it.
class ScopedNames {
public:
    /// `id`: the caller's own number for the declaration. Add all, then index().
    void add(std::string_view name, Span scope, std::uint32_t id) {
        by_name_[name].push_back({scope, id, kNone});
    }

    void index() {
        for (auto& [name, rows] : by_name_) {
            std::ranges::stable_sort(rows, {}, [](const Row& r) { return r.scope.begin; });
            for (std::uint32_t r = 1; r < rows.size(); ++r) {
                auto up = r - 1;
                while (up != kNone && rows[up].scope.end < rows[r].scope.end) {
                    up = rows[up].around;
                }
                rows[r].around = up;
            }
        }
    }

    /// Calls `fn(id)` for the declarations of `name` whose scope holds `at`,
    /// innermost first and the later of one scope first, until it says true.
    template <class Fn>
    void around(std::string_view name, std::uint32_t at, Fn&& fn) const {
        const auto found = by_name_.find(name);
        if (found == by_name_.end()) {
            return;
        }
        const auto& rows = found->second;
        const auto after =
            std::ranges::upper_bound(rows, at, {}, [](const Row& r) { return r.scope.begin; });
        for (auto r = after == rows.begin() ? kNone
                                            : static_cast<std::uint32_t>(after - rows.begin() - 1);
             r != kNone; r = rows[r].around) {
            if (at < rows[r].scope.end && fn(rows[r].id)) {
                return;
            }
        }
    }

private:
    struct Row {
        Span scope;
        std::uint32_t id;
        std::uint32_t around; // the row of the nearest scope holding this one
    };

    std::unordered_map<std::string_view, std::vector<Row>> by_name_;
};

/// Collects during the scope walk; `finish` ties what it has to the file's
/// final reference rows.
class CppLocals {
public:
    struct Name {
        std::string_view text;
        std::uint32_t at; // where it becomes visible
        Span scope;
        CppScope kind;
        std::string_view type;
        bool used;
    };

    struct Argument {
        std::uint32_t call; // the callee name's first byte
        std::string_view type;
        std::string_view variable = {}; // whose type it is, if a local is called that
        std::uint32_t at = 0;
    };

    void add(const Name& name) { names_.push_back(name); }

    void add(const Argument& argument) {
        if (!argument.type.empty()) {
            arguments_.push_back(argument);
        }
    }

    void finish(FileFacts& facts, Interner& intern, std::string_view source);

private:
    /// Calls `fn(row of names_)` for the block-scope names `text` can mean at
    /// `at`, innermost first, until it says true.
    template <class Fn>
    void around(std::string_view text, std::uint32_t at, Fn&& fn) const;
    /// `name` is in a branch of an `#if` that does not hold `at`.
    bool doubtful(const Name& name, std::uint32_t at, const CppFacts& cpp) const;
    void index(const CppFacts& cpp);
    void bind_references(FileFacts& facts, std::string_view source);
    void bind_arguments(FileFacts& facts, Interner& intern) const;

    std::vector<Name> names_;
    std::vector<Argument> arguments_;
    ScopedNames by_name_; // these three: the rows of names_, usings and conditionals
    ScopedNames usings_;
    ScopedNames branches_;
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CPP_LOCALS_HPP
