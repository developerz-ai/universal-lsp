#include "analysis/index/symbol_table.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <array>

namespace ulsp::analysis::index {
namespace {

// The first sentence-ish of a doc comment, comment markers stripped: enough
// for BM25 to match "parses the config" without indexing whole essays.
std::string doc_head_of(std::string_view doc) {
    constexpr std::size_t kMax = 160;
    std::string out;
    bool space = false;
    for (const char c : doc.substr(0, std::min(doc.size(), kMax * 2))) {
        if (c == '/' || c == '*' || c == '#' || c == '"' || c == '\'' || c == '-' || c == '!') {
            space = true;
            continue;
        }
        if (c == ' ' || c == '\n' || c == '\t' || c == '\r') {
            space = true;
            continue;
        }
        if (space && !out.empty()) {
            out += ' ';
        }
        space = false;
        out += c;
        if (out.size() >= kMax) {
            break;
        }
    }
    return out;
}

std::string_view slice(std::string_view text, extract::Span s) {
    return s.empty() || s.end > text.size() ? std::string_view{}
                                            : text.substr(s.begin, s.end - s.begin);
}

} // namespace

std::uint8_t path_flags(std::string_view path) {
    std::uint8_t out = 0;
    const std::string p = "/" + std::string(path);
    for (const std::string_view seg :
         {"/test/", "/tests/", "/spec/", "/__tests__/", "/testdata/"}) {
        if (p.find(seg) != std::string::npos) {
            out |= symbol_flags::test;
        }
    }
    const auto base = p.substr(p.rfind('/') + 1);
    for (const std::string_view mark :
         {".test.", ".spec.", "_test.", "_spec.", "Test.", "Tests."}) {
        if (base.find(mark) != std::string::npos) {
            out |= symbol_flags::test;
        }
    }
    if (base.starts_with("test_")) {
        out |= symbol_flags::test;
    }
    // The trees workspace::default_excludes skips as vendored: re-included by
    // config, they still rank below the code the user wrote.
    for (const std::string_view seg :
         {"/third_party/", "/vendor/", "/node_modules/", "/generated/", "/__generated__/", "/dist/",
          "/build/", "/external/", "/extern/", "/deps/", "/.yarn/", "/bower_components/", "/Pods/",
          "/Carthage/"}) {
        if (p.find(seg) != std::string::npos) {
            out |= symbol_flags::vendored;
        }
    }
    for (const std::string_view mark : {".generated.", ".pb.", ".min.", "_pb2."}) {
        if (base.find(mark) != std::string::npos) {
            out |= symbol_flags::vendored;
        }
    }
    return out;
}

SymbolTable::SymbolTable() : strings_(std::make_shared<core::StringStore>()) {}

void SymbolTable::add_file(std::string_view path, const extract::FileFacts& facts,
                           std::string_view text, std::span<const std::uint64_t> nodes) {
    if (!nodes.empty() && nodes.size() != facts.defs.size()) {
        throw core::InvariantError("index::SymbolTable::add_file",
                                   std::to_string(nodes.size()) + " node ids for " +
                                       std::to_string(facts.defs.size()) + " definitions in '" +
                                       std::string(path) + "'",
                                   "pass one node per definition, or none");
    }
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
        node_id.push_back(nodes.empty() ? 0 : nodes[i]);
        body_xxh3.push_back(core::hash64(slice(text, d.range[i].bytes)));
        sig_xxh3.push_back(core::hash64(slice(text, d.signature[i])));
        doc_sid.push_back(strings.intern(doc_head_of(slice(text, d.doc[i]))));
        pr_score.push_back(0.0F);
        const bool exported = (d.modifiers[i] & extract::modifier::exported) != 0 ||
                              d.visibility[i] == extract::Visibility::public_;
        flags.push_back(
            static_cast<std::uint8_t>(base_flags | (exported ? symbol_flags::exported : 0)));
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

void SymbolTable::set_text_digest(Row r, std::string_view doc_head, std::uint64_t body,
                                  std::uint64_t signature) {
    if (r >= size()) {
        throw core::InvariantError("index::SymbolTable::set_text_digest",
                                   "row " + std::to_string(r) + " of " + std::to_string(size()),
                                   "digest only rows add_file created");
    }
    doc_sid.set(r, strings_->intern(doc_head));
    body_xxh3.set(r, body);
    sig_xxh3.set(r, signature);
}

extract::SymbolKey SymbolTable::key(Row r) const {
    const auto source = path(r);
    const auto rows = rows_of(source);
    if (rows.empty() || r < rows.front() || r > rows.back()) {
        throw core::InvariantError("index::SymbolTable::key",
                                   "row " + std::to_string(r) + " is not a live row of '" +
                                       std::string(source) + "'",
                                   "ask for the key of a live row");
    }
    const auto qualified = qname_sid[r];
    const auto row_kind = kind[r];
    std::uint32_t ordinal = 0;
    for (Row o = rows.front(); o < r; ++o) {
        ordinal += qname_sid[o] == qualified && kind[o] == row_kind ? 1U : 0U;
    }
    const auto def = graph::def_kind(row_kind);
    if (!def) {
        throw core::InvariantError("index::SymbolTable::key",
                                   "row " + std::to_string(r) + " has kind '" +
                                       std::string(graph::to_string(row_kind)) +
                                       "', which no definition has",
                                   "rows come from add_file or a cache of it");
    }
    return extract::SymbolKey::make(source, strings_->str(qualified), *def, ordinal);
}

RowRange SymbolTable::rows_of(std::string_view path) const {
    const auto it = by_file_.find(path);
    return it == by_file_.end() ? RowRange{}
                                : RowRange(it->second.first, it->second.first + it->second.count);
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
    const std::array sizes{qname_sid.size(),  kind.size(),     lang.size(),       file.size(),
                           start_byte.size(), end_byte.size(), start_line.size(), end_line.size(),
                           parent.size(),     node_id.size(),  body_xxh3.size(),  sig_xxh3.size(),
                           doc_sid.size(),    pr_score.size(), flags.size()};
    for (const auto n : sizes) {
        if (n != rows) {
            throw core::InvariantError("index::SymbolTable::restore",
                                       "columns of " + std::to_string(rows) + " and " +
                                           std::to_string(n) + " rows",
                                       "restore every column from the same table");
        }
    }
    for (std::size_t row = 0; row < rows; ++row) {
        const auto max_sid = std::max({name_sid[row], qname_sid[row], file[row], doc_sid[row]});
        if (max_sid >= strings->size() || lang[row] >= languages.size()) {
            throw core::InvariantError("index::SymbolTable::restore",
                                       "row " + std::to_string(row) +
                                           " names a string or language the table does not hold",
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
