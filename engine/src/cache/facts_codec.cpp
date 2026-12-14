#include "engine/cache/facts_codec.hpp"

#include "engine/cache/cold_block.hpp"
#include "engine/cache/column_codec.hpp"
#include "ref_flags.hpp"

#include <algorithm>
#include <initializer_list>
#include <type_traits>
#include <utility>

namespace ulsp::cache {
namespace {

using analysis::extract::FileFacts;

void check_rows(const ByteReader& in, std::size_t expected, std::size_t got, const char* column) {
    if (expected != got) {
        in.fail(std::string("column ") + column + " has " + std::to_string(got) + " rows, " +
                std::to_string(expected) + " expected");
    }
}

template <class T>
void read_column(ByteReader& in, std::vector<T>& column, std::size_t rows, const char* name) {
    columns::get_column(in, column);
    check_rows(in, rows, column.size(), name);
}

/// One that a language without it leaves empty.
template <class T>
void read_optional(ByteReader& in, std::vector<T>& column, std::size_t rows, const char* name) {
    columns::get_column(in, column);
    check_rows(in, column.empty() ? 0 : rows, column.size(), name);
}

void check_enclosing(const ByteReader& in, const std::vector<std::uint32_t>& column,
                     std::size_t defs, const char* what) {
    if (std::ranges::any_of(column, [defs](std::uint32_t def) {
            return def != analysis::extract::kNone && def >= defs;
        })) {
        in.fail(std::string(what) + " enclosing definition is out of range");
    }
}

/// Calls `table(column)` for the size column of each C++ table, then `column(column, name)` for
/// those parallel to it: the one place their order is written. The tables of FileFacts itself:
template <class Facts, class Table, class Column>
void namespace_columns(Facts& f, Table&& table, Column&& column) {
    auto& directives = f.namespace_directives;
    table(directives.name);
    column(directives.statement, "namespace_directives.statement");
    column(directives.scope, "namespace_directives.scope");
    column(directives.scope_kind, "namespace_directives.scope_kind");
    auto& aliases = f.namespace_aliases;
    table(aliases.name);
    column(aliases.target, "namespace_aliases.target");
    column(aliases.statement, "namespace_aliases.statement");
    column(aliases.scope, "namespace_aliases.scope");
    column(aliases.scope_kind, "namespace_aliases.scope_kind");
}

template <class Cpp, class Table, class Column>
void cpp_columns(Cpp& cpp, Table&& table, Column&& column) {
    auto& usings = cpp.usings;
    table(usings.path);
    column(usings.statement, "cpp.usings.statement");
    column(usings.scope, "cpp.usings.scope");
    column(usings.scope_kind, "cpp.usings.scope_kind");
    column(usings.enumerators, "cpp.usings.enumerators");
    table(cpp.hidden.name);
    column(cpp.hidden.at, "cpp.hidden.at");
    column(cpp.hidden.scope, "cpp.hidden.scope");
    column(cpp.hidden.scope_kind, "cpp.hidden.scope_kind");
    table(cpp.macro);
    column(cpp.macro_at, "cpp.macro_at");
    table(cpp.conditionals);
    column(cpp.condition, "cpp.condition");
    table(cpp.inline_namespaces);
    table(cpp.argument_call);
    column(cpp.argument_type, "cpp.argument_type");
    table(cpp.arity.call);
    column(cpp.arity.passed, "cpp.arity.passed");
    table(cpp.arity.function);
    column(cpp.arity.least, "cpp.arity.least");
    column(cpp.arity.most, "cpp.arity.most");
    column(cpp.arity.parameters, "cpp.arity.parameters");
}

void encode_cpp(ByteWriter& out, const FileFacts& f) {
    const auto table = [&](const auto& column) { columns::put_column(out, column); };
    const auto column = [&](const auto& c, const char*) { columns::put_column(out, c); };
    namespace_columns(f, table, column);
    cpp_columns(*f.cpp, table, column);
}

std::size_t cpp_column_count() {
    std::size_t count = 0;
    const analysis::extract::CppFacts none;
    cpp_columns(none, [&](const auto&) { ++count; }, [&](const auto&, const char*) { ++count; });
    return count;
}

/// `f.cpp` is allocated only for a file that has some.
void decode_cpp(ByteReader& in, FileFacts& f, bool include_once) {
    using analysis::extract::CppScope;
    std::size_t rows = 0;
    const auto table = [&]<class T>(std::vector<T>& column) {
        columns::get_column(in, column);
        rows = column.size();
    };
    const auto column = [&]<class T>(std::vector<T>& c, const char* name) {
        read_column(in, c, rows, name);
        if constexpr (std::is_same_v<T, CppScope>) {
            if (std::ranges::any_of(c, [](CppScope s) { return s > CppScope::block; })) {
                in.fail(std::string("column ") + name + " holds no C++ scope kind");
            }
        }
    };
    namespace_columns(f, table, column);
    if (include_once) {
        f.cpp.edit().include_once = true;
    }
    // An empty column is one zero byte: another language's file allocates nothing.
    static const std::size_t count = cpp_column_count();
    if (in.skip_zeros(count)) {
        return;
    }
    auto& cpp = f.cpp.edit();
    cpp_columns(cpp, table, column);
    const auto past = [](const std::vector<std::uint32_t>& c, std::size_t size) {
        return std::ranges::any_of(c, [size](std::uint32_t row) { return row >= size; });
    };
    if (past(cpp.inline_namespaces, f.defs.size()) || past(cpp.argument_call, f.refs.size()) ||
        past(cpp.arity.call, f.refs.size()) || past(cpp.arity.function, f.defs.size()) ||
        !std::ranges::is_sorted(cpp.argument_call) || !std::ranges::is_sorted(cpp.arity.call) ||
        !std::ranges::is_sorted(cpp.arity.function)) {
        in.fail("a C++ fact names no definition or reference row");
    }
    const auto& usings = cpp.usings;
    for (std::size_t row = 0; row < usings.size(); ++row) {
        const auto statement = usings.statement[row];
        const auto scope = usings.scope[row];
        if (statement.begin > statement.end || scope.begin > statement.begin ||
            statement.end > scope.end) {
            in.fail("a using-declaration lies outside its scope");
        }
    }
}

/// Everything but the key, the summary and the failure: what a lazy entry
/// leaves encoded until a consumer reads the facts.
void encode_body(ByteWriter& out, const FileFacts& f,
                 const std::vector<indexer::DefDigest>& digests) {
    out.str(f.language);
    out.str(f.package);
    out.str(f.strings);
    out.u8(static_cast<std::uint8_t>((f.partial ? 1U : 0U) | (f.syntax_errors ? 2U : 0U) |
                                     (f.unparsed ? 4U : 0U) | (f.cpp_preproc_sensitive ? 8U : 0U) |
                                     (f.cpp->include_once ? 16U : 0U)));
    out.u8(static_cast<std::uint8_t>(f.skip));

    const auto& d = f.defs;
    columns::put_column(out, d.kind);
    columns::put_column(out, d.name);
    columns::put_column(out, d.qualified_name);
    columns::put_column(out, d.range);
    columns::put_column(out, d.name_range);
    columns::put_column(out, d.signature);
    columns::put_column(out, d.doc);
    columns::put_column(out, d.visibility);
    columns::put_column(out, d.modifiers);
    columns::put_column(out, d.parent);
    columns::put_column(out, d.ordinal);
    columns::put_column(out, d.type);
    columns::put_column(out, d.static_parameters);

    const auto& p = f.params;
    columns::put_column(out, p.owner);
    columns::put_column(out, p.name);
    columns::put_column(out, p.span);
    columns::put_column(out, p.keyword);

    const auto& r = f.refs;
    columns::put_column(out, detail::ref_flags(r));
    columns::put_column(out, r.name);
    columns::put_column(out, r.range);
    columns::put_column(out, r.enclosing);
    columns::put_column(out, r.keyword_labels);
    columns::put_column(out, r.keyword_calls);
    columns::put_column(out, r.receiver);
    columns::put_column(out, r.receiver_type);

    const auto& i = f.imports;
    columns::put_column(out, i.spec);
    columns::put_column(out, i.range);
    columns::put_column(out, i.first_bound);
    columns::put_column(out, i.bound_count);
    columns::put_column(out, i.bound_names);
    columns::put_column(out, i.reexport);
    columns::put_column(out, i.visible_until);

    encode_cpp(out, f);

    columns::put_column(out, f.literals.label);
    columns::put_column(out, f.literals.value);
    columns::put_column(out, f.literals.range);

    columns::put_column(out, f.tests.kind);
    columns::put_column(out, f.tests.name);
    columns::put_column(out, f.tests.range);
    columns::put_column(out, f.tests.def);

    columns::put_column(out, f.bindings.name);
    columns::put_column(out, f.bindings.type);
    columns::put_column(out, f.bindings.scope);
    columns::put_column(out, f.bindings.at);
    columns::put_column(out, f.bindings.region);

    columns::put_column(out, f.code_spans.text);
    columns::put_column(out, f.code_spans.line);
    columns::put_column(out, f.code_spans.section);

    out.u32(static_cast<std::uint32_t>(digests.size()));
    for (const indexer::DefDigest& dg : digests) {
        out.str(dg.doc_head);
        out.u64(dg.body);
        out.u64(dg.signature);
    }
}

/// Every column, up to the digests.
void decode_facts(ByteReader& in, FileFacts& f) {
    f.language = std::string(in.str());
    f.package = std::string(in.str());
    f.strings = std::string(in.str());
    const auto bits = in.u8();
    f.partial = (bits & 1U) != 0;
    f.syntax_errors = (bits & 2U) != 0;
    f.unparsed = (bits & 4U) != 0;
    f.cpp_preproc_sensitive = (bits & 8U) != 0;
    const bool include_once = (bits & 16U) != 0;
    f.skip = static_cast<analysis::extract::SkipReason>(in.u8());

    auto& d = f.defs;
    columns::get_column(in, d.kind);
    const auto defs = d.kind.size();
    read_column(in, d.name, defs, "defs.name");
    read_column(in, d.qualified_name, defs, "defs.qualified_name");
    read_column(in, d.range, defs, "defs.range");
    read_column(in, d.name_range, defs, "defs.name_range");
    read_column(in, d.signature, defs, "defs.signature");
    read_column(in, d.doc, defs, "defs.doc");
    read_column(in, d.visibility, defs, "defs.visibility");
    read_column(in, d.modifiers, defs, "defs.modifiers");
    read_column(in, d.parent, defs, "defs.parent");
    read_column(in, d.ordinal, defs, "defs.ordinal");
    read_column(in, d.type, defs, "defs.type");
    read_optional(in, d.static_parameters, defs, "defs.static_parameters");

    auto& p = f.params;
    columns::get_column(in, p.owner);
    const auto params = p.owner.size();
    read_column(in, p.name, params, "params.name");
    read_column(in, p.span, params, "params.span");
    read_column(in, p.keyword, params, "params.keyword");
    for (std::size_t k = 0; k < params; ++k) {
        const auto owner = p.owner[k];
        if (owner >= defs || (d.kind[owner] != analysis::extract::DefKind::function &&
                              d.kind[owner] != analysis::extract::DefKind::method)) {
            in.fail("a parameter's owner is not a function definition");
        }
        if (k != 0 && (owner < p.owner[k - 1] || p.span[k].begin <= p.span[k - 1].begin)) {
            in.fail("parameters are not in document order");
        }
    }

    auto& r = f.refs;
    detail::split_ref_flags(in, r);
    const auto refs = r.context.size();
    read_column(in, r.name, refs, "refs.name");
    read_column(in, r.range, refs, "refs.range");
    read_column(in, r.enclosing, refs, "refs.enclosing");
    check_enclosing(in, r.enclosing, defs, "a reference's");
    columns::get_column(in, r.keyword_labels);
    read_column(in, r.keyword_calls, r.keyword_labels.size(), "refs.keyword_calls");
    for (std::size_t k = 0; k < r.keyword_labels.size(); ++k) {
        const auto label = r.keyword_labels[k];
        const auto call = r.keyword_calls[k];
        if (label >= refs || (k != 0 && label <= r.keyword_labels[k - 1]) ||
            r.context[label] != analysis::extract::RefContext::read ||
            (call != analysis::extract::kNone &&
             (call >= label || r.context[call] != analysis::extract::RefContext::call))) {
            in.fail("invalid keyword call reference");
        }
    }
    read_column(in, r.receiver, refs, "refs.receiver");
    read_column(in, r.receiver_type, refs, "refs.receiver_type");

    auto& i = f.imports;
    columns::get_column(in, i.spec);
    const auto imports = i.spec.size();
    read_column(in, i.range, imports, "imports.range");
    read_column(in, i.first_bound, imports, "imports.first_bound");
    read_column(in, i.bound_count, imports, "imports.bound_count");
    columns::get_column(in, i.bound_names);
    read_column(in, i.reexport, imports, "imports.reexport");
    read_column(in, i.visible_until, imports, "imports.visible_until");

    decode_cpp(in, f, include_once);

    columns::get_column(in, f.literals.label);
    const auto literals = f.literals.label.size();
    read_column(in, f.literals.value, literals, "literals.value");
    read_column(in, f.literals.range, literals, "literals.range");

    columns::get_column(in, f.tests.kind);
    const auto tests = f.tests.kind.size();
    read_column(in, f.tests.name, tests, "tests.name");
    read_column(in, f.tests.range, tests, "tests.range");
    read_column(in, f.tests.def, tests, "tests.def");

    columns::get_column(in, f.bindings.name);
    const auto bindings = f.bindings.name.size();
    read_column(in, f.bindings.type, bindings, "bindings.type");
    read_column(in, f.bindings.scope, bindings, "bindings.scope");
    check_enclosing(in, f.bindings.scope, defs, "a binding's");
    read_optional(in, f.bindings.at, bindings, "bindings.at");
    read_optional(in, f.bindings.region, bindings, "bindings.region");

    columns::get_column(in, f.code_spans.text);
    const auto spans = f.code_spans.text.size();
    read_column(in, f.code_spans.line, spans, "code_spans.line");
    read_column(in, f.code_spans.section, spans, "code_spans.section");
    // A StrRef past the string pool would read out of bounds later: check now.
    const auto in_pool = [&](analysis::extract::StrRef s) {
        return std::uint64_t{s.offset} + s.length <= f.strings.size();
    };
    using Names = std::vector<analysis::extract::StrRef>;
    for (const Names* column : std::initializer_list<const Names*>{&d.name,
                                                                   &d.qualified_name,
                                                                   &d.type,
                                                                   &d.static_parameters,
                                                                   &p.name,
                                                                   &r.name,
                                                                   &r.receiver,
                                                                   &r.receiver_type,
                                                                   &i.spec,
                                                                   &i.bound_names,
                                                                   &f.namespace_directives.name,
                                                                   &f.namespace_aliases.name,
                                                                   &f.namespace_aliases.target,
                                                                   &f.cpp->usings.path,
                                                                   &f.cpp->hidden.name,
                                                                   &f.cpp->macro,
                                                                   &f.cpp->argument_type,
                                                                   &f.literals.label,
                                                                   &f.literals.value,
                                                                   &f.tests.name,
                                                                   &f.bindings.name,
                                                                   &f.bindings.type,
                                                                   &f.code_spans.text,
                                                                   &f.code_spans.section}) {
        for (const auto s : *column) {
            if (!in_pool(s)) {
                in.fail("a string reference points past the string pool");
            }
        }
    }
}

template <class T>
void keep_rows(std::vector<T>& column, const std::vector<std::uint32_t>& rows) {
    std::vector<T> kept;
    kept.reserve(rows.size());
    for (const auto row : rows) {
        kept.push_back(column[row]);
    }
    column = std::move(kept);
}

/// resolve::FactsSource's surface: no literals or code spans, and of the references only
/// the `inherit` ones — a class's bases, which another file's member lookup
/// walks — in order, every column. Parameters stay: another file's keyword
/// label binds one.
void to_surface(FileFacts& f) {
    auto& r = f.refs;
    std::vector<std::uint32_t> bases;
    for (std::uint32_t k = 0; k < r.size(); ++k) {
        if (r.context[k] == analysis::extract::RefContext::inherit) {
            bases.push_back(k);
        }
    }
    keep_rows(r.context, bases);
    keep_rows(r.name, bases);
    keep_rows(r.range, bases);
    keep_rows(r.enclosing, bases);
    keep_rows(r.receiver, bases);
    keep_rows(r.receiver_is_path, bases);
    keep_rows(r.receiver_type, bases);
    keep_rows(r.receiver_via, bases);
    // Their rows index the references just dropped.
    r.keyword_labels = {};
    r.keyword_calls = {};
    if (f.cpp.allocated()) {
        auto& cpp = f.cpp.edit();
        cpp.argument_call = {};
        cpp.argument_type = {};
        cpp.arity.call = {};
        cpp.arity.passed = {};
    }
    f.literals = {};
    f.code_spans = {};
}

indexer::Extracted::Body decode_body(std::string_view encoded) {
    std::string scratch;
    ByteReader in(decode_cold_block(encoded, scratch), "FACTS entry");
    indexer::Extracted::Body body;
    decode_facts(in, body.facts);
    const auto defs = body.facts.defs.size();
    const auto digests = in.count(1 + 8 + 8);
    check_rows(in, defs, digests, "digests");
    body.digests.reserve(digests);
    for (std::uint32_t k = 0; k < digests; ++k) {
        indexer::DefDigest dg;
        dg.doc_head = std::string(in.str());
        dg.body = in.u64();
        dg.signature = in.u64();
        body.digests.push_back(std::move(dg));
    }
    in.expect_done();
    return body;
}

/// The digests that follow are not read: the whole entry was checked when
/// its segment was (an XXH3 per section), and a full decode checks its end.
std::unique_ptr<const FileFacts> decode_surface(std::string_view encoded) {
    std::string scratch;
    ByteReader in(decode_cold_block(encoded, scratch), "FACTS entry");
    auto f = std::make_unique<FileFacts>();
    decode_facts(in, *f);
    to_surface(*f);
    return f;
}

constexpr unsigned unparsed_bit = 1U;
constexpr unsigned syntax_errors_bit = 2U;

} // namespace

void encode_extracted(ByteWriter& out, const indexer::Extracted& ex) {
    out.pod(ex.key.content);
    out.u64(ex.key.extractor_version);
    const indexer::FactsSummary& s = ex.summary();
    out.str(s.language);
    out.u32(s.defs);
    out.u8(static_cast<std::uint8_t>((s.unparsed ? unparsed_bit : 0U) |
                                     (s.syntax_errors ? syntax_errors_bit : 0U)));
    out.str(ex.failure);
    if (!ex.encoded_body().empty()) {
        out.str(ex.encoded_body()); // still the bytes it was read from: no decode
        return;
    }
    ByteWriter body;
    encode_body(body, ex.facts(), ex.digests());
    out.str(encode_cold_block(body.take()));
}

std::shared_ptr<const indexer::Extracted> decode_extracted(ByteReader& in,
                                                           std::shared_ptr<const void> keep) {
    analysis::extract::FactsKey key;
    key.content = in.pod<core::Hash128>();
    key.extractor_version = in.u64();
    indexer::FactsSummary summary;
    summary.language = std::string(in.str());
    summary.defs = in.u32();
    const auto bits = in.u8();
    if ((bits & ~(unparsed_bit | syntax_errors_bit)) != 0) {
        in.fail("summary flags " + std::to_string(bits) + " hold stray bits");
    }
    summary.unparsed = (bits & unparsed_bit) != 0;
    summary.syntax_errors = (bits & syntax_errors_bit) != 0;
    std::string failure(in.str());
    const std::string_view body = in.str();
    if (keep != nullptr) {
        return std::make_shared<indexer::Extracted>(key, std::move(summary), std::move(failure),
                                                    body, std::move(keep), decode_body,
                                                    decode_surface);
    }
    auto decoded = decode_body(body);
    if (indexer::summarize(decoded.facts) != summary) {
        in.fail("the entry's summary disagrees with its facts");
    }
    return std::make_shared<indexer::Extracted>(key, std::move(decoded.facts),
                                                std::move(decoded.digests), std::move(failure));
}

} // namespace ulsp::cache
