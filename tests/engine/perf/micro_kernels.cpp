#include "micro_kernels.hpp"

#include "analysis/index/symbol_table.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/search/symbol_search.hpp"
#include "analysis/types/infer.hpp"
#include "engine/core/error.hpp"
#include "engine/core/string_store.hpp"
#include "engine/text/line_index.hpp"

#include <array>
#include <cstddef>
#include <random>
#include <string>
#include <vector>

namespace ulsp::perf {
namespace {

using analysis::extract::FileFacts;

constexpr std::uint32_t kSeed = 12345;

// --- position: wire <-> internal offsets, the protocol boundary ------------

/// A source text with every width a UTF-16 conversion branches on — ASCII,
/// 2- and 3-byte, astral (surrogate pairs) — and all three line endings.
std::string mixed_text(std::uint32_t divisor) {
    constexpr std::array<std::string_view, 6> pieces{
        "let value = 42; ",
        "caf\xc3\xa9 ",
        "\xe2\x82\xac\xe2\x82\xac ",
        "\xf0\x9f\x98\x80 ",
        "x\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x92\xbb ",
        "return;"};
    constexpr std::array<std::string_view, 3> endings{"\n", "\r\n", "\r"};
    std::mt19937 rng(kSeed);
    std::uniform_int_distribution<std::size_t> piece(0, pieces.size() - 1);
    std::string text;
    for (std::uint32_t line = 0; line < 2000 / divisor; ++line) {
        for (int i = 0; i < 8; ++i) {
            text += pieces.at(piece(rng));
        }
        text += endings.at(line % endings.size());
    }
    return text;
}

class PositionKernel final : public Kernel {
public:
    explicit PositionKernel(std::uint32_t divisor) : text_(mixed_text(divisor)) {}

    std::uint64_t run() override {
        const text::LineIndex lines(text_);
        std::uint64_t sum = 0;
        for (std::uint32_t l = 0; l < lines.line_count(); ++l) {
            const std::string_view line = lines.line_text(core::LineNo(l));
            const auto start = lines.line_start(core::LineNo(l)).value();
            for (std::uint32_t b = 0; b <= line.size(); ++b) {
                if (b < line.size() && (static_cast<unsigned char>(line[b]) & 0xC0U) == 0x80U) {
                    continue; // inside a character: not an internal offset
                }
                const auto wire =
                    lines.to_wire(core::ByteOffset(start + b), text::PositionEncoding::utf16);
                sum += lines.from_wire(wire, text::PositionEncoding::utf16).value().value();
            }
        }
        return sum;
    }

private:
    std::string text_;
};

// --- interner: the read model's string store -------------------------------

class InternerKernel final : public Kernel {
public:
    explicit InternerKernel(std::uint32_t divisor) {
        const auto n = static_cast<int>(100000 / divisor);
        std::mt19937 rng(kSeed);
        std::uniform_int_distribution<int> id(0, (n / 2) - 1); // ~half the interns are repeats
        words_.reserve(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) {
            words_.push_back("symbol_" + std::to_string(id(rng)) + "_name");
        }
    }

    std::uint64_t run() override {
        core::StringStore store;
        std::uint64_t sum = 0;
        for (const std::string& w : words_) {
            sum += store.intern(w);
        }
        for (const std::string& w : words_) {
            sum += store.find(w).value_or(0) + store.str(store.intern(w)).size();
        }
        return sum + store.size();
    }

private:
    std::vector<std::string> words_;
};

// --- search: symbol search over a synthetic table --------------------------

constexpr std::array<std::string_view, 24> kWords{
    "parse", "load",  "config", "user",   "session", "token", "cache",  "request",
    "index", "graph", "node",   "edge",   "query",   "error", "stream", "buffer",
    "queue", "order", "render", "update", "delete",  "find",  "merge",  "commit"};

std::string symbol_name(std::mt19937& rng, std::uint32_t i) {
    std::uniform_int_distribution<std::size_t> word(0, kWords.size() - 1);
    std::string out;
    for (int p = 0; p < 3; ++p) {
        std::string w(kWords.at(word(rng)));
        if (i % 3 == 0) {
            out += (p == 0 ? "" : "_") + w; // snake
        } else {
            if (p > 0) {
                w[0] = static_cast<char>(w[0] - 'a' + 'A'); // camel
            }
            out += w;
        }
    }
    return out + std::to_string(i % 97);
}

FileFacts synthetic_file(std::mt19937& rng, std::uint32_t first, std::uint32_t count,
                         std::vector<std::string>& names) {
    using namespace analysis::extract;
    FileFacts f;
    f.language = "typescript";
    for (std::uint32_t i = 0; i < count; ++i) {
        names.push_back(symbol_name(rng, first + i));
        const StrRef ref{static_cast<std::uint32_t>(f.strings.size()),
                         static_cast<std::uint32_t>(names.back().size())};
        f.strings += names.back();
        auto& d = f.defs;
        d.kind.push_back(i % 5 == 0 ? DefKind::class_ : DefKind::function);
        d.name.push_back(ref);
        d.qualified_name.push_back(ref);
        d.range.push_back({.bytes = {i * 40, (i * 40) + 30},
                           .start_line = i * 3,
                           .start_col = 0,
                           .end_line = (i * 3) + 2,
                           .end_col = 0});
        d.name_range.push_back(d.range.back());
        d.signature.push_back({});
        d.doc.push_back({});
        d.visibility.push_back(Visibility::unspecified);
        d.modifiers.push_back(0);
        d.parent.push_back(kNone);
        d.ordinal.push_back(0);
    }
    return f;
}

/// 20k symbols in 200 files: big enough for every candidate path (prefix,
/// trigram AND, the typo fallback, BM25), small enough for callgrind.
struct SearchInput {
    analysis::index::SymbolTable table;
    std::vector<std::string> exact;
    std::vector<std::string> fragments;
    std::vector<std::string> typos;

    explicit SearchInput(std::uint32_t divisor) {
        const std::uint32_t total = 20000 / divisor;
        constexpr std::uint32_t per_file = 100;
        std::mt19937 rng(kSeed);
        std::vector<std::string> names;
        for (std::uint32_t first = 0; first < total; first += per_file) {
            table.add_file("src/m" + std::to_string(first / 2000) + "/f" + std::to_string(first) +
                               ".ts",
                           synthetic_file(rng, first, per_file, names), "", {});
        }
        std::uniform_int_distribution<std::size_t> pick(0, names.size() - 1);
        for (std::size_t i = 0; i < 100 / divisor; ++i) {
            const std::string& n = names[pick(rng)];
            exact.push_back(n);
            fragments.push_back(n.substr(0, std::min<std::size_t>(n.size(), 4 + (i % 6))));
            std::string t = n;
            std::swap(t[3], t[4]); // a transposition typo
            typos.push_back(std::move(t));
        }
    }
};

class SearchBuildKernel final : public Kernel {
public:
    explicit SearchBuildKernel(std::uint32_t divisor) : input_(divisor) {}

    std::uint64_t run() override {
        const analysis::search::SymbolSearch search(input_.table);
        return search.exact(input_.exact.front()).size();
    }

private:
    SearchInput input_;
};

class SearchQueryKernel final : public Kernel {
public:
    explicit SearchQueryKernel(std::uint32_t divisor) : input_(divisor) {}

    std::uint64_t run() override {
        std::uint64_t sum = 0;
        for (const auto* queries : {&input_.exact, &input_.fragments, &input_.typos}) {
            for (const std::string& q : *queries) {
                for (const auto& hit : search_.search(q)) {
                    sum += hit.row;
                }
            }
        }
        return sum;
    }

private:
    SearchInput input_;
    analysis::search::SymbolSearch search_{input_.table};
};

// --- types: whole-file inference, what every save of a Python file pays -----

/// Annotated classes whose methods read and write members, wide calls and
/// lists, and module functions with nested ones (each let-generalized): the
/// shapes a large hand-written module is made of.
std::string python_module(std::uint32_t divisor) {
    std::string text = "from other import Remote\n\n";
    for (std::uint32_t i = 0; i < 60 / divisor; ++i) {
        const auto n = std::to_string(i);
        text += "class Store" + n +
                ":\n"
                "    limit: int = 10\n\n"
                "    def __init__(self, remote: Remote, name: str, count=0, flag=None):\n"
                "        self.remote = remote\n"
                "        self.name = name\n"
                "        self.count = count\n\n"
                "    def find(self, key: str, *args, **kwargs) -> 'Store" +
                n +
                "':\n"
                "        # a comment between statements\n"
                "        if self.count > self.limit and key not in args:\n"
                "            self.remote.fetch(key, self.name, 1, 2.5, None, True, 'x')\n"
                "        found = self.remote.session(key).lookup(self.name)\n"
                "        return self if found else Store" +
                n +
                "(self.remote, key)\n\n"
                "    def each(self):\n"
                "        for item in self.remote.items([1, 2, 3, 4, 5, 6]):\n"
                "            yield item.name\n\n"
                "def build" +
                n +
                "(remote: Remote, name='store'):\n"
                "    store = Store" +
                n +
                "(remote, name)\n\n"
                "    def again(key):\n"
                "        return store.find(key).find(name)\n\n"
                "    names = {k: v for k, v in store.each() if v}\n"
                "    return again(names) or store\n\n";
    }
    return text;
}

class TypesPythonKernel final : public Kernel {
public:
    explicit TypesPythonKernel(std::uint32_t divisor) : text_(python_module(divisor)) {}

    std::uint64_t run() override {
        const auto types =
            analysis::types::infer(*index_, ts_tree_root_node(tree_.get()), text_, {});
        std::uint64_t sum = types->steps();
        for (const auto& site : types->sites()) {
            sum += types->known(site.type) ? site.span.begin : 0;
        }
        return sum;
    }

private:
    std::string text_;
    const analysis::types::RuleIndex* index_ = analysis::types::builtin_rule_index("python");
    analysis::parse::TreeHandle tree_ =
        analysis::parse::parse(
            {.language = analysis::parse::LanguageRegistry::builtin().find("python")->ts_language(),
             .bytes = text_,
             .old_tree = nullptr,
             .included_ranges = {}},
            {})
            .value();
};

template <class K>
std::unique_ptr<Kernel> make(std::uint32_t divisor) {
    return std::make_unique<K>(divisor);
}

const std::array kAll{
    KernelSpec{"position", "UTF-16 <-> byte offsets, every char boundary of a 2k-line mixed text",
               make<PositionKernel>},
    KernelSpec{"interner", "100k interns (half repeats) + 100k finds in a StringStore",
               make<InternerKernel>},
    KernelSpec{"search_build", "SymbolSearch over 20k symbols: prefix, trigram, BM25",
               make<SearchBuildKernel>},
    KernelSpec{"search_query", "300 queries over 20k symbols: exact, fragment, typo",
               make<SearchQueryKernel>},
    KernelSpec{"types_python", "Tier 3 inference over a 2k-line Python module, already parsed",
               make<TypesPythonKernel>},
};

} // namespace

std::span<const KernelSpec> kernels() {
    return kAll;
}

const KernelSpec& kernel(std::string_view name) {
    std::string known;
    for (const KernelSpec& k : kAll) {
        if (k.name == name) {
            return k;
        }
        known += (known.empty() ? "" : ", ") + std::string(k.name);
    }
    throw core::ConfigError("engine_micro_bench", "no kernel named '" + std::string(name) + "'",
                            "pick one of: " + known);
}

} // namespace ulsp::perf
