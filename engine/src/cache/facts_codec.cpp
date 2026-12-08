#include "engine/cache/facts_codec.hpp"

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
    column = in.pods<T>();
    check_rows(in, rows, column.size(), name);
}

} // namespace

void encode_extracted(ByteWriter& out, const indexer::Extracted& ex) {
    out.pod(ex.key.content);
    out.u64(ex.key.extractor_version);
    const FileFacts& f = ex.facts;
    out.str(f.language);
    out.str(f.strings);
    out.u8(static_cast<std::uint8_t>((f.partial ? 1U : 0U) | (f.syntax_errors ? 2U : 0U) |
                                     (f.unparsed ? 4U : 0U)));
    out.u8(static_cast<std::uint8_t>(f.skip));
    out.str(ex.failure);

    const auto& d = f.defs;
    out.pods(d.kind);
    out.pods(d.name);
    out.pods(d.qualified_name);
    out.pods(d.range);
    out.pods(d.name_range);
    out.pods(d.signature);
    out.pods(d.doc);
    out.pods(d.visibility);
    out.pods(d.modifiers);
    out.pods(d.parent);
    out.pods(d.ordinal);
    out.pods(d.type);

    const auto& r = f.refs;
    out.pods(r.context);
    out.pods(r.name);
    out.pods(r.range);
    out.pods(r.enclosing);
    out.pods(r.receiver);
    out.pods(r.receiver_is_path);
    out.pods(r.receiver_type);
    out.pods(r.receiver_via);

    const auto& i = f.imports;
    out.pods(i.spec);
    out.pods(i.range);
    out.pods(i.first_bound);
    out.pods(i.bound_count);
    out.pods(i.bound_names);

    out.pods(f.literals.label);
    out.pods(f.literals.value);
    out.pods(f.literals.range);

    out.pods(f.tests.kind);
    out.pods(f.tests.name);
    out.pods(f.tests.range);
    out.pods(f.tests.def);

    out.pods(f.bindings.name);
    out.pods(f.bindings.type);
    out.pods(f.bindings.scope);

    out.u32(static_cast<std::uint32_t>(ex.digests.size()));
    for (const indexer::DefDigest& dg : ex.digests) {
        out.str(dg.doc_head);
        out.u64(dg.body);
        out.u64(dg.signature);
    }
}

std::shared_ptr<const indexer::Extracted> decode_extracted(ByteReader& in) {
    auto ex = std::make_shared<indexer::Extracted>();
    ex->key.content = in.pod<core::Hash128>();
    ex->key.extractor_version = in.u64();
    FileFacts& f = ex->facts;
    f.language = std::string(in.str());
    f.strings = std::string(in.str());
    const auto bits = in.u8();
    f.partial = (bits & 1U) != 0;
    f.syntax_errors = (bits & 2U) != 0;
    f.unparsed = (bits & 4U) != 0;
    f.skip = static_cast<analysis::extract::SkipReason>(in.u8());
    ex->failure = std::string(in.str());

    auto& d = f.defs;
    d.kind = in.pods<analysis::extract::DefKind>();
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

    auto& r = f.refs;
    r.context = in.pods<analysis::extract::RefContext>();
    const auto refs = r.context.size();
    read_column(in, r.name, refs, "refs.name");
    read_column(in, r.range, refs, "refs.range");
    read_column(in, r.enclosing, refs, "refs.enclosing");
    read_column(in, r.receiver, refs, "refs.receiver");
    read_column(in, r.receiver_is_path, refs, "refs.receiver_is_path");
    read_column(in, r.receiver_type, refs, "refs.receiver_type");
    read_column(in, r.receiver_via, refs, "refs.receiver_via");
    for (const auto via : r.receiver_via) {
        if (via > analysis::extract::TypeVia::call_result) {
            in.fail("refs.receiver_via holds " + std::to_string(static_cast<int>(via)) +
                    ", not a TypeVia");
        }
    }

    auto& i = f.imports;
    i.spec = in.pods<analysis::extract::StrRef>();
    const auto imports = i.spec.size();
    read_column(in, i.range, imports, "imports.range");
    read_column(in, i.first_bound, imports, "imports.first_bound");
    read_column(in, i.bound_count, imports, "imports.bound_count");
    i.bound_names = in.pods<analysis::extract::StrRef>();

    f.literals.label = in.pods<analysis::extract::StrRef>();
    const auto literals = f.literals.label.size();
    read_column(in, f.literals.value, literals, "literals.value");
    read_column(in, f.literals.range, literals, "literals.range");

    f.tests.kind = in.pods<analysis::extract::TestKind>();
    const auto tests = f.tests.kind.size();
    read_column(in, f.tests.name, tests, "tests.name");
    read_column(in, f.tests.range, tests, "tests.range");
    read_column(in, f.tests.def, tests, "tests.def");

    f.bindings.name = in.pods<analysis::extract::StrRef>();
    const auto bindings = f.bindings.name.size();
    read_column(in, f.bindings.type, bindings, "bindings.type");
    read_column(in, f.bindings.scope, bindings, "bindings.scope");

    const auto digests = in.count(4 + 8 + 8);
    check_rows(in, defs, digests, "digests");
    ex->digests.reserve(digests);
    for (std::uint32_t k = 0; k < digests; ++k) {
        indexer::DefDigest dg;
        dg.doc_head = std::string(in.str());
        dg.body = in.u64();
        dg.signature = in.u64();
        ex->digests.push_back(std::move(dg));
    }
    // A StrRef past the string pool would read out of bounds later: check now.
    const auto in_pool = [&](analysis::extract::StrRef s) {
        return std::uint64_t{s.offset} + s.length <= f.strings.size();
    };
    for (const auto* column :
         {&d.name, &d.qualified_name, &d.type, &r.name, &r.receiver, &r.receiver_type, &i.spec,
          &i.bound_names, &f.literals.label, &f.literals.value, &f.tests.name, &f.bindings.name,
          &f.bindings.type}) {
        for (const auto s : *column) {
            if (!in_pool(s)) {
                in.fail("a string reference points past the string pool");
            }
        }
    }
    return ex;
}

} // namespace ulsp::cache
