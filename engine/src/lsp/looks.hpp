// How the text of a file writes its names, and what says which name each is: what two versions of
// one file are compared by (compared.hpp).
#ifndef ULSP_ENGINE_SRC_LSP_LOOKS_HPP
#define ULSP_ENGINE_SRC_LSP_LOOKS_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {

using WrittenNames = std::set<std::string_view>;

/// The names that the code of `facts` writes, or goes by without writing them.
WrittenNames names_used(const analysis::extract::FileFacts& facts);

/// Where a file has its names from.
struct Said {
    std::vector<std::string> of_names;
    std::set<std::string_view> whole; // the modules it takes with all that they have
};

/// Of the names in `used`, and of the bases of the definitions called one of `known` in full.
Said said_by(const analysis::extract::FileFacts& facts, const WrittenNames& used,
             const WrittenNames& known);

/// Which of the stretches of a text are around a place: a binary search, and one step for each
/// that ended before it. For who asks at every reference of a file.
class Stretches {
public:
    explicit Stretches(std::span<const analysis::extract::Span> spans);

    /// Their rows in `spans`, sorted.
    std::vector<std::uint32_t> around(std::uint32_t at) const;

private:
    struct Row {
        analysis::extract::Span span;
        std::uint32_t row = 0;
        std::uint32_t outer = 0; // the last before it in which it begins, plus one; 0: none
    };

    std::vector<Row> rows_; // by where they begin
};

/// The ways in which a file writes a name.
class Looks {
public:
    /// Which of the definitions of its name one is, by its index in the facts.
    using Ordinal = std::function<std::uint32_t(std::uint32_t def)>;

    /// `facts` must outlive it. `ordinal`: where another text's count is meant, not that of
    /// `facts`.
    explicit Looks(const analysis::extract::FileFacts& facts, Ordinal ordinal = {});

    /// `visit(ref, look)` for each reference that writes `name`.
    void each(std::string_view name,
              const std::function<void(std::uint32_t ref, const std::string& look)>& visit) const;

    /// Whether `ref` says what it is called on: `rows[0].open()` does not, and looks as
    /// `till().open()`.
    bool tells(std::uint32_t ref) const;

private:
    /// The statements that say what one name is.
    struct Binders {
        /// Those that all of the file sees, by the function whose call runs them, in the order of
        /// the text: where each begins, and a digest of which they are up to it.
        std::map<std::uint32_t, std::vector<std::pair<std::uint32_t, std::uint64_t>>> everywhere;
        std::uint64_t all = 0;   // the digest of them all
        std::uint32_t count = 0; // of both kinds

        /// One that the code of a block sees.
        struct InBlock {
            std::uint32_t number = 0; // among all, in the order of the text
            std::uint32_t begin = 0;
            std::uint32_t runs = 0;
        };

        std::vector<InBlock> in_blocks;
        Stretches seen{{}}; // of in_blocks
    };

    std::string of(std::uint32_t ref) const;
    std::string given(std::uint32_t ref) const;
    std::string_view held(std::string_view name, std::uint32_t ref) const;
    std::string bound(std::string_view path, std::uint32_t ref) const;
    std::string blocks_around(std::uint32_t at) const;

    const analysis::extract::FileFacts& facts_;
    Ordinal ordinal_;
    std::unordered_map<std::string_view, std::vector<std::uint32_t>> refs_; // by what they write
    /// Rows of the bindings, by name and by the scope that has them.
    std::map<std::pair<std::string_view, std::uint32_t>, std::vector<std::uint32_t>> bindings_;
    std::map<std::string_view, Binders> bound_; // by name, but for members
    Stretches blocks_;                          // of namespace_directives
};

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_LOOKS_HPP
