#include "analysis/index/symbol_table.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "analysis/index/vendored.hpp"
#include "engine/core/error.hpp"

#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <utility>

namespace ulsp::analysis::index {
std::string_view vendored_directory(std::string_view path) {
    // Names workspace::Config::verdict judges by: indexed because git tracks what is in
    // them, or because a config asked, they still rank below the rest.
    constexpr std::array<std::string_view, 14> names{
        "third_party", "vendor",   "node_modules", "generated", "__generated__", "dist",
        "build",       "external", "extern",       "deps",      ".yarn",         "bower_components",
        "Pods",        "Carthage"};
    for (std::size_t at = 0; at < path.size();) {
        const auto slash = path.find('/', at);
        if (slash == std::string_view::npos) {
            break; // the file itself
        }
        if (std::ranges::find(names, path.substr(at, slash - at)) != names.end()) {
            return path.substr(at, path.rfind('/') - at);
        }
        at = slash + 1;
    }
    return {};
}

bool in_test_directory(std::string_view path) {
    using namespace std::string_view_literals;
    for (auto slash = path.find('/'); slash != std::string_view::npos; slash = path.find('/')) {
        const auto directory = path.substr(0, slash);
        for (const auto name : {"test"sv, "tests"sv, "spec"sv, "__tests__"sv, "testdata"sv}) {
            if (directory == name) {
                return true;
            }
        }
        path.remove_prefix(slash + 1);
    }
    return false;
}

bool test_path(std::string_view path) {
    using namespace std::string_view_literals;
    if (in_test_directory(path)) {
        return true;
    }
    path = path.substr(path.rfind('/') + 1); // npos + 1 is 0
    // Each of the marks ends in a dot.
    for (auto dot = path.find('.'); dot != std::string_view::npos; dot = path.find('.', dot + 1)) {
        const auto before = path.substr(0, dot);
        for (const auto mark : {".test"sv, ".spec"sv, "_test"sv, "_spec"sv, "Test"sv, "Tests"sv}) {
            if (before.ends_with(mark)) {
                return true;
            }
        }
    }
    return path.starts_with("test_");
}

std::uint8_t path_flags(std::string_view path) {
    std::uint8_t out = test_path(path) ? symbol_flags::test : 0;
    const auto base = path.substr(path.rfind('/') + 1); // npos + 1 is 0
    if (!vendored_directory(path).empty()) {
        out |= symbol_flags::vendored;
    }
    for (const std::string_view mark : {".generated.", ".pb.", ".min.", "_pb2."}) {
        if (base.find(mark) != std::string_view::npos) {
            out |= symbol_flags::vendored;
        }
    }
    return out;
}

namespace {

/// The docs of files whose text was at hand.
class ReadDocs final : public DocHeads {
public:
    ReadDocs() = default;

    explicit ReadDocs(std::map<std::string, std::vector<std::string>, std::less<>> docs)
        : docs_(std::move(docs)) {}

    std::vector<std::string> doc_heads(std::string_view path) const override {
        const auto it = docs_.find(path);
        return it == docs_.end() ? std::vector<std::string>{} : it->second;
    }

    /// These, and `path`'s are `docs`.
    std::shared_ptr<const DocHeads> with(std::string_view path,
                                         std::vector<std::string> docs) const {
        auto all = docs_;
        all.insert_or_assign(std::string(path), std::move(docs));
        return std::make_shared<const ReadDocs>(std::move(all));
    }

private:
    std::map<std::string, std::vector<std::string>, std::less<>> docs_;
};

} // namespace

SymbolTable::SymbolTable() : strings_(std::make_shared<core::StringStore>()) {}

void SymbolTable::add_file(std::string_view path, const extract::FileFacts& facts,
                           std::string_view text) {
    add_file(path, facts);
    auto docs = doc_heads_of(facts, text);
    if (docs_ == nullptr && docs.empty()) {
        return;
    }
    const auto* read = dynamic_cast<const ReadDocs*>(docs_.get());
    if (docs_ != nullptr && read == nullptr) {
        throw core::InvariantError("index::SymbolTable::add_file",
                                   "'" + std::string(path) + "' has a text, and the docs of " +
                                       "this table are asked of whoever set_docs() named",
                                   "give all files their text, or none");
    }
    docs_ = read == nullptr ? ReadDocs().with(path, std::move(docs))
                            : read->with(path, std::move(docs));
}

void SymbolTable::add_file(std::string_view path, const extract::FileFacts& facts) {
    remove_file(path);
    auto& strings = *strings_;
    const auto path_sid = strings.intern(path);
    auto lang_it = std::ranges::find(languages_, facts.language);
    if (lang_it == languages_.end()) {
        languages_.push_back(facts.language);
        lang_it = languages_.end() - 1;
    }
    const auto lang_id = static_cast<std::uint8_t>(lang_it - languages_.begin());
    const auto base_flags = path_flags(path);
    const auto first = static_cast<Row>(size());
    const auto& d = facts.defs;
    const auto titles = extract::titled_tests(facts);
    const auto confined = extract::confined(facts);
    for (std::uint32_t i = 0; i < d.size(); ++i) {
        name_sid.push_back(strings.intern(facts.str(d.name[i])));
        qname_sid.push_back(strings.intern(facts.str(d.qualified_name[i])));
        kind.push_back(graph::node_kind(d.kind[i]));
        lang.push_back(lang_id);
        file.push_back(path_sid);
        start_byte.push_back(d.range[i].bytes.begin);
        end_byte.push_back(d.range[i].bytes.end);
        start_line.push_back(d.range[i].start_line);
        end_line.push_back(d.range[i].end_line);
        parent.push_back(d.parent[i] == extract::kNone ? kNoRow : first + d.parent[i]);
        pr_score.push_back(0.0F);
        const bool exported = (d.modifiers[i] & extract::modifier::exported) != 0 ||
                              d.visibility[i] == extract::Visibility::public_ ||
                              d.visibility[i] == extract::Visibility::package;
        const bool quoted = facts.quoted_at(d.name_range[i].bytes.begin) != extract::kNone;
        flags.push_back(static_cast<std::uint8_t>(
            base_flags | (exported ? symbol_flags::exported : 0) |
            (std::ranges::binary_search(titles, i) ? symbol_flags::test : 0) |
            (quoted ? symbol_flags::quoted : 0) |
            (std::ranges::binary_search(confined, i) ? symbol_flags::confined : 0) |
            ((d.modifiers[i] & extract::modifier::receiver) != 0 ? symbol_flags::extension : 0)));
        const auto key =
            extract::SymbolKey::make(path, facts.str(d.qualified_name[i]), d.kind[i], d.ordinal[i]);
        key_prefix.push_back(static_cast<std::uint32_t>(key.hash().high >> 32U));
    }
    by_file_[strings.str(path_sid)] = {first, static_cast<Row>(d.size())};
    live_ += d.size();
}

void SymbolTable::remove_file(std::string_view path) {
    const auto it = by_file_.find(path);
    if (it == by_file_.end()) {
        return;
    }
    const auto [first, count] = it->second;
    for (Row r = first; r < first + count; ++r) {
        flags.mut(r) |= symbol_flags::dead;
    }
    live_ -= count;
    by_file_.erase(it);
}

extract::SymbolKey SymbolTable::key(Row r) const {
    const auto rows = rows_of(path(r));
    if (rows.empty() || r < rows.front() || r > rows.back()) {
        throw core::InvariantError("index::SymbolTable::key",
                                   "row " + std::to_string(r) + " is not a live row of '" +
                                       std::string(path(r)) + "'",
                                   "ask for the key of a live row");
    }
    std::uint32_t ordinal = 0;
    for (Row o = rows.front(); o < r; ++o) {
        ordinal += qname_sid[o] == qname_sid[r] && kind[o] == kind[r] ? 1U : 0U;
    }
    const auto def = graph::def_kind(kind[r]);
    if (!def) {
        throw core::InvariantError("index::SymbolTable::key",
                                   "row " + std::to_string(r) + " has kind '" +
                                       std::string(graph::to_string(kind[r])) +
                                       "', which no definition has",
                                   "rows come from add_file or a cache of it");
    }
    return extract::SymbolKey::make(path(r), qualified_name(r), *def, ordinal);
}

std::string_view DocReader::of(Row r) {
    if (const auto path = table_.path(r); path != path_) {
        path_ = path;
        const auto it = table_.by_file_.find(path);
        const auto rows = it == table_.by_file_.end() ? SymbolTable::Span{} : it->second;
        first_ = rows.first;
        docs_ = rows.count == 0 || table_.docs_ == nullptr ? std::vector<std::string>{}
                                                           : table_.docs_->doc_heads(path);
        if (!docs_.empty() && docs_.size() != rows.count) {
            throw core::InvariantError("index::DocReader",
                                       std::to_string(docs_.size()) + " docs for the " +
                                           std::to_string(rows.count) + " definitions of '" +
                                           std::string(path) + "'",
                                       "give a file the docs of the facts its rows are from");
        }
    }
    return r >= first_ && r - first_ < docs_.size() ? std::string_view(docs_[r - first_])
                                                    : std::string_view{};
}

RowRange SymbolTable::rows_of(std::string_view path) const {
    const auto it = by_file_.find(path);
    return it == by_file_.end() ? RowRange{}
                                : RowRange(it->second.first, it->second.first + it->second.count);
}

bool SymbolTable::has_path_with(std::string_view part) const {
    return !part.empty() && std::ranges::any_of(by_file_, [&](const auto& entry) {
        return entry.first.find(part) != std::string_view::npos;
    });
}

std::vector<SymbolTable::FileRows> SymbolTable::file_rows() const {
    std::vector<FileRows> out;
    out.reserve(by_file_.size());
    for (const auto& [path, span] : by_file_) {
        if (span.count != 0) { // a file without definitions has no row to name its path
            out.push_back({file[span.first], span.first, span.count});
        }
    }
    return out;
}

void SymbolTable::restore(std::shared_ptr<core::StringStore> strings,
                          std::vector<std::string> languages, std::span<const FileRows> files) {
    const auto rows = size();
    const std::array sizes{qname_sid.size(),  kind.size(),       lang.size(),
                           file.size(),       start_byte.size(), end_byte.size(),
                           start_line.size(), end_line.size(),   parent.size(),
                           pr_score.size(),   flags.size(),      key_prefix.size()};
    for (const auto n : sizes) {
        if (n != rows) {
            throw core::InvariantError("index::SymbolTable::restore",
                                       "columns of " + std::to_string(rows) + " and " +
                                           std::to_string(n) + " rows",
                                       "restore every column from the same table");
        }
    }
    strings_ = std::move(strings);
    languages_ = std::move(languages);
    by_file_.clear();
    by_file_.reserve(files.size());
    live_ = 0;
    for (const auto& f : files) {
        if (f.count == 0 || f.first + f.count > rows || f.first + f.count < f.first ||
            file[f.first] != f.path) {
            throw core::InvariantError("index::SymbolTable::restore",
                                       "file rows " + std::to_string(f.first) + "+" +
                                           std::to_string(f.count) + " of " + std::to_string(rows),
                                       "restore the file index saved with these columns");
        }
        by_file_[strings_->str(f.path)] = {f.first, f.count};
        live_ += f.count;
    }
}

} // namespace ulsp::analysis::index
