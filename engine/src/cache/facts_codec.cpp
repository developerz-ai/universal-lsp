#include "engine/cache/facts_codec.hpp"

#include "engine/cache/cold_block.hpp"
#include "engine/cache/column_codec.hpp"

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
    column = columns::get_column<T>(in);
    check_rows(in, rows, column.size(), name);
}

// A reference's context, receiver typing and path flag share one byte:
// bits 0-2 the RefContext, 3-4 the TypeVia, 5 receiver_is_path.
constexpr unsigned via_shift = 3;
constexpr unsigned path_bit = 5;
static_assert(static_cast<unsigned>(analysis::extract::RefContext::decorate) < (1U << via_shift),
              "a new RefContext needs a wider field in the reference flags");
static_assert(static_cast<unsigned>(analysis::extract::TypeVia::member_path) < 4U,
              "a new TypeVia needs a wider field in the reference flags");

std::vector<std::uint8_t> ref_flags(const analysis::extract::Refs& r) {
    std::vector<std::uint8_t> out(r.size());
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = static_cast<std::uint8_t>(static_cast<unsigned>(r.context[i]) |
                                           (static_cast<unsigned>(r.receiver_via[i]) << via_shift) |
                                           (r.receiver_is_path[i] != 0 ? 1U << path_bit : 0U));
    }
    return out;
}

void split_ref_flags(ByteReader& in, analysis::extract::Refs& r) {
    const auto flags = columns::get_column<std::uint8_t>(in);
    r.context.resize(flags.size());
    r.receiver_via.resize(flags.size());
    r.receiver_is_path.resize(flags.size());
    for (std::size_t i = 0; i < flags.size(); ++i) {
        const unsigned f = flags[i];
        const unsigned via = (f >> via_shift) & 3U;
        if (via > static_cast<unsigned>(analysis::extract::TypeVia::member_path) ||
            (f >> (path_bit + 1)) != 0) {
            in.fail("reference flags " + std::to_string(f) + " hold no TypeVia or stray bits");
        }
        r.context[i] = static_cast<analysis::extract::RefContext>(f & 7U);
        r.receiver_via[i] = static_cast<analysis::extract::TypeVia>(via);
        r.receiver_is_path[i] = static_cast<std::uint8_t>((f >> path_bit) & 1U);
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
                                     (f.unparsed ? 4U : 0U) | (f.cpp_preproc_sensitive ? 8U : 0U)));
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
    columns::put_column(out, ref_flags(r));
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

    const auto& directives = f.namespace_directives;
    columns::put_column(out, directives.name);
    columns::put_column(out, directives.statement);
    columns::put_column(out, directives.scope);
    columns::put_column(out, directives.signature_types);

    const auto& aliases = f.namespace_aliases;
    columns::put_column(out, aliases.name);
    columns::put_column(out, aliases.target);
    columns::put_column(out, aliases.statement);
    columns::put_column(out, aliases.scope);

    const auto& using_decls = f.using_declarations;
    columns::put_column(out, using_decls.name);
    columns::put_column(out, using_decls.statement);
    columns::put_column(out, using_decls.scope);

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
    f.skip = static_cast<analysis::extract::SkipReason>(in.u8());

    auto& d = f.defs;
    d.kind = columns::get_column<analysis::extract::DefKind>(in);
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
    d.static_parameters = columns::get_column<analysis::extract::StrRef>(in);
    if (!d.static_parameters.empty() && d.static_parameters.size() != defs) {
        in.fail("defs.static_parameters has the wrong number of rows");
    }

    auto& p = f.params;
    p.owner = columns::get_column<std::uint32_t>(in);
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
    split_ref_flags(in, r);
    const auto refs = r.context.size();
    read_column(in, r.name, refs, "refs.name");
    read_column(in, r.range, refs, "refs.range");
    read_column(in, r.enclosing, refs, "refs.enclosing");
    for (const auto enclosing : r.enclosing) {
        if (enclosing != analysis::extract::kNone && enclosing >= defs) {
            in.fail("a reference's enclosing definition is out of range");
        }
    }
    r.keyword_labels = columns::get_column<std::uint32_t>(in);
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
    i.spec = columns::get_column<analysis::extract::StrRef>(in);
    const auto imports = i.spec.size();
    read_column(in, i.range, imports, "imports.range");
    read_column(in, i.first_bound, imports, "imports.first_bound");
    read_column(in, i.bound_count, imports, "imports.bound_count");
    i.bound_names = columns::get_column<analysis::extract::StrRef>(in);
    read_column(in, i.reexport, imports, "imports.reexport");

    auto& directives = f.namespace_directives;
    directives.name = columns::get_column<analysis::extract::StrRef>(in);
    read_column(in, directives.statement, directives.name.size(), "namespace_directives.statement");
    read_column(in, directives.scope, directives.name.size(), "namespace_directives.scope");
    directives.signature_types = columns::get_column<std::uint32_t>(in);
    for (std::size_t s = 0; s < directives.signature_types.size(); ++s) {
        const auto ref = directives.signature_types[s];
        if (directives.size() != 1 || ref >= r.size() ||
            (s != 0 && ref <= directives.signature_types[s - 1])) {
            in.fail("invalid C++ namespace directive reference row");
        }
    }

    auto& aliases = f.namespace_aliases;
    aliases.name = columns::get_column<analysis::extract::StrRef>(in);
    read_column(in, aliases.target, aliases.name.size(), "namespace_aliases.target");
    read_column(in, aliases.statement, aliases.name.size(), "namespace_aliases.statement");
    read_column(in, aliases.scope, aliases.name.size(), "namespace_aliases.scope");

    auto& using_decls = f.using_declarations;
    using_decls.name = columns::get_column<analysis::extract::StrRef>(in);
    read_column(in, using_decls.statement, using_decls.name.size(), "using_declarations.statement");
    read_column(in, using_decls.scope, using_decls.name.size(), "using_declarations.scope");
    for (std::size_t row = 0; row < using_decls.size(); ++row) {
        const auto statement = using_decls.statement[row];
        const auto scope = using_decls.scope[row];
        if (statement.begin > statement.end || scope.begin > scope.end ||
            scope.begin > statement.begin || statement.end > scope.end) {
            in.fail("a using declaration lies outside its scope");
        }
    }

    f.literals.label = columns::get_column<analysis::extract::StrRef>(in);
    const auto literals = f.literals.label.size();
    read_column(in, f.literals.value, literals, "literals.value");
    read_column(in, f.literals.range, literals, "literals.range");

    f.tests.kind = columns::get_column<analysis::extract::TestKind>(in);
    const auto tests = f.tests.kind.size();
    read_column(in, f.tests.name, tests, "tests.name");
    read_column(in, f.tests.range, tests, "tests.range");
    read_column(in, f.tests.def, tests, "tests.def");

    f.bindings.name = columns::get_column<analysis::extract::StrRef>(in);
    const auto bindings = f.bindings.name.size();
    read_column(in, f.bindings.type, bindings, "bindings.type");
    read_column(in, f.bindings.scope, bindings, "bindings.scope");
    for (const auto scope : f.bindings.scope) {
        if (scope != analysis::extract::kNone && scope >= defs) {
            in.fail("a binding's enclosing definition is out of range");
        }
    }
    // A StrRef past the string pool would read out of bounds later: check now.
    const auto in_pool = [&](analysis::extract::StrRef s) {
        return std::uint64_t{s.offset} + s.length <= f.strings.size();
    };
    for (const auto* column :
         {&d.name, &d.qualified_name, &d.type, &d.static_parameters, &p.name, &r.name, &r.receiver,
          &r.receiver_type, &i.spec, &i.bound_names, &aliases.name, &aliases.target,
          &using_decls.name, &f.literals.label, &f.literals.value, &f.tests.name, &f.bindings.name,
          &f.bindings.type}) {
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

/// resolve::FactsSource's surface: no literals, and of the references only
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
    f.literals = {};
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
FileFacts decode_surface(std::string_view encoded) {
    std::string scratch;
    ByteReader in(decode_cold_block(encoded, scratch), "FACTS entry");
    FileFacts f;
    decode_facts(in, f);
    to_surface(f);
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
