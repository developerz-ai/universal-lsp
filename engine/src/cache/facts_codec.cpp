#include "engine/cache/facts_codec.hpp"

#include "analysis/resolve/facts_source.hpp"
#include "cpp_facts_codec.hpp"
#include "engine/cache/cold_block.hpp"
#include "engine/cache/column_codec.hpp"
#include "facts_checks.hpp"
#include "ref_flags.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::cache {
namespace {

using analysis::extract::FileFacts;
using detail::check_rows;
using detail::read_column;
using detail::read_optional;

/// What a definition's digest leaves unsaid: hashes do not compress, and these two are half of
/// them. Told by comparing the hashes themselves, so any digest comes back as it was.
constexpr unsigned signature_is_body = 1U;
constexpr unsigned no_shape = 2U;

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
    columns::put_column(out, d.parameters);
    columns::put_column(out, d.block);
    columns::put_column(out, d.receiver);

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
    columns::put_column(out, r.mixin);
    if (f.language == "csharp") {
        columns::put_column(out, d.csharp_identity);
        columns::put_column(out, r.csharp_identity);
    }

    const auto& i = f.imports;
    columns::put_column(out, i.spec);
    columns::put_column(out, i.range);
    columns::put_column(out, i.first_bound);
    columns::put_column(out, i.bound_count);
    columns::put_column(out, i.bound_names);
    columns::put_column(out, i.reexport);
    columns::put_column(out, i.conditional);
    columns::put_column(out, i.restriction);
    columns::put_column(out, i.visible);
    columns::put_column(out, i.bound_visible);
    columns::put_column(out, i.exported_names);
    columns::put_column(out, i.project_wide);

    detail::encode_cpp(out, f);

    columns::put_column(out, f.literals.label);
    columns::put_column(out, f.literals.value);
    columns::put_column(out, f.literals.range);

    columns::put_column(out, f.tests.kind);
    columns::put_column(out, f.tests.name);
    columns::put_column(out, f.tests.range);
    columns::put_column(out, f.tests.def);

    columns::put_column(out, f.routes->def);
    columns::put_column(out, f.routes->handler);
    columns::put_column(out, f.routes->controller);
    columns::put_column(out, f.routes->action);
    columns::put_column(out, f.routes->exact);

    columns::put_column(out, f.bindings.name);
    columns::put_column(out, f.bindings.type);
    columns::put_column(out, f.bindings.scope);
    columns::put_column(out, f.bindings.at);
    columns::put_column(out, f.bindings.region);

    columns::put_column(out, f.code_spans->text);
    columns::put_column(out, f.code_spans->line);
    columns::put_column(out, f.code_spans->section);
    columns::put_column(out, f.macro_blocks);
    columns::put_column(out, f.macro_names);
    columns::put_column(out, f.given->text);
    columns::put_column(out, f.given->macro);
    columns::put_column(out, f.given->outer);
    columns::put_column(out, f.snippets);
    columns::put_column(out, f.snippet_languages);

    out.u32(static_cast<std::uint32_t>(digests.size()));
    for (const indexer::DefDigest& dg : digests) {
        out.u8(static_cast<std::uint8_t>((dg.signature == dg.body ? signature_is_body : 0U) |
                                         (dg.shape == 0 ? no_shape : 0U)));
    }
    for (const indexer::DefDigest& dg : digests) {
        out.u64(dg.body);
        if (dg.signature != dg.body) {
            out.u64(dg.signature);
        }
        if (dg.shape != 0) {
            out.u64(dg.shape);
        }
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
    detail::check_nested(in, d.parent, "a definition");
    read_column(in, d.ordinal, defs, "defs.ordinal");
    read_column(in, d.type, defs, "defs.type");
    read_optional(in, d.parameters, defs, "defs.parameters");
    read_optional(in, d.block, defs, "defs.block");
    read_optional(in, d.receiver, defs, "defs.receiver");

    auto& p = f.params;
    columns::get_column(in, p.owner);
    const auto params = p.owner.size();
    read_column(in, p.name, params, "params.name");
    read_column(in, p.span, params, "params.span");
    read_column(in, p.keyword, params, "params.keyword");
    for (std::size_t k = 0; k < params; ++k) {
        const auto owner = p.owner[k];
        if (owner >= defs || !analysis::extract::callable(d.kind[owner])) {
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
    detail::check_definitions(in, r.enclosing, defs, "a reference's enclosing");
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
    read_column(in, r.mixin, refs, "refs.mixin");
    if (f.language == "csharp") {
        read_optional(in, d.csharp_identity, defs, "defs.csharp_identity");
        read_optional(in, r.csharp_identity, refs, "refs.csharp_identity");
        // Empty entries also represent unsupported or incomplete syntax.
        // No arity is inferred from an empty entry on either decode path.
        for (const auto& column : {&d.csharp_identity, &r.csharp_identity}) {
            for (const auto value : *column) {
                if (value.offset > f.strings.size() ||
                    value.length > f.strings.size() - value.offset) {
                    in.fail("C# type identity lies outside the string pool");
                }
            }
        }
    }

    auto& i = f.imports;
    columns::get_column(in, i.spec);
    const auto imports = i.spec.size();
    read_column(in, i.range, imports, "imports.range");
    read_column(in, i.first_bound, imports, "imports.first_bound");
    read_column(in, i.bound_count, imports, "imports.bound_count");
    columns::get_column(in, i.bound_names);
    detail::check_bound_names(in, i);
    read_column(in, i.reexport, imports, "imports.reexport");
    read_column(in, i.conditional, imports, "imports.conditional");
    read_column(in, i.restriction, imports, "imports.restriction");
    read_column(in, i.visible, imports, "imports.visible");
    read_column(in, i.bound_visible, i.bound_names.size(), "imports.bound_visible");
    read_column(in, i.exported_names, i.bound_names.size(), "imports.exported_names");
    read_column(in, i.project_wide, imports, "imports.project_wide");

    detail::decode_cpp(in, f, include_once);

    columns::get_column(in, f.literals.label);
    const auto literals = f.literals.label.size();
    read_column(in, f.literals.value, literals, "literals.value");
    read_column(in, f.literals.range, literals, "literals.range");

    columns::get_column(in, f.tests.kind);
    const auto tests = f.tests.kind.size();
    read_column(in, f.tests.name, tests, "tests.name");
    read_column(in, f.tests.range, tests, "tests.range");
    read_column(in, f.tests.def, tests, "tests.def");
    detail::check_definitions(in, f.tests.def, defs, "a test's");

    if (!in.skip_zeros(5)) { // five empty columns: most files have no route
        auto& routes = f.routes.edit();
        columns::get_column(in, routes.def);
        const auto rows = routes.def.size();
        read_column(in, routes.handler, rows, "routes.handler");
        read_column(in, routes.controller, rows, "routes.controller");
        read_column(in, routes.action, rows, "routes.action");
        read_column(in, routes.exact, rows, "routes.exact");
        detail::check_routes(in, f);
        detail::check_definitions(in, routes.handler, defs, "a route's handler's");
    }

    columns::get_column(in, f.bindings.name);
    const auto bindings = f.bindings.name.size();
    read_column(in, f.bindings.type, bindings, "bindings.type");
    read_column(in, f.bindings.scope, bindings, "bindings.scope");
    detail::check_definitions(in, f.bindings.scope, defs, "a binding's enclosing");
    read_column(in, f.bindings.at, f.language == "cpp" ? bindings : 0, "bindings.at");
    read_optional(in, f.bindings.region, bindings, "bindings.region");

    if (!in.skip_zeros(3)) { // nor code in its prose
        auto& spans = f.code_spans.edit();
        columns::get_column(in, spans.text);
        const auto rows = spans.text.size();
        read_column(in, spans.line, rows, "code_spans.line");
        read_column(in, spans.section, rows, "code_spans.section");
    }
    columns::get_column(in, f.macro_blocks);
    read_column(in, f.macro_names, f.macro_blocks.size(), "macro_names");
    if (!in.skip_zeros(3)) { // most files give no macro an item
        auto& given = f.given.edit();
        columns::get_column(in, given.text);
        const auto rows = given.text.size();
        read_column(in, given.macro, rows, "given.macro");
        read_column(in, given.outer, rows, "given.outer");
        detail::check_nested(in, given.outer, "a macro call");
    }
    columns::get_column(in, f.snippets);
    read_column(in, f.snippet_languages, f.snippets.size(), "snippet_languages");
    detail::check_strings(in, f);
    if (f.language == "java" || f.language == "kotlin" || f.language == "csharp" ||
        f.language == "swift") {
        detail::check_places(in, f);
    }
}

indexer::Extracted::Body decode_body(std::string_view encoded) {
    std::string scratch;
    ByteReader in(decode_cold_block(encoded, scratch), "FACTS entry");
    indexer::Extracted::Body body;
    decode_facts(in, body.facts);
    const auto defs = body.facts.defs.size();
    const auto digests = in.count(1 + 8);
    check_rows(in, defs, digests, "digests");
    std::vector<std::uint8_t> unsaid(digests);
    for (auto& bits : unsaid) {
        bits = in.u8();
        if ((bits & ~(signature_is_body | no_shape)) != 0) {
            in.fail("a digest says something this build does not know");
        }
    }
    body.digests.reserve(digests);
    for (const auto bits : unsaid) {
        indexer::DefDigest dg;
        dg.body = in.u64();
        dg.signature = (bits & signature_is_body) != 0 ? dg.body : in.u64();
        dg.shape = (bits & no_shape) != 0 ? 0 : in.u64();
        body.digests.push_back(dg);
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
    analysis::resolve::reduce_to_surface(*f);
    detail::drop_unused_strings(*f);
    return f;
}

constexpr unsigned unparsed_bit = 1U;
constexpr unsigned syntax_errors_bit = 2U;
constexpr unsigned tests_bit = 4U;
constexpr unsigned named_tests_bit = 8U;
constexpr unsigned sets_autoload_bit = 16U;
constexpr unsigned provides_bit = 32U;
constexpr unsigned found_by_no_name_bit = 64U;
constexpr unsigned summary_bits = unparsed_bit | syntax_errors_bit | tests_bit | named_tests_bit |
                                  sets_autoload_bit | provides_bit | found_by_no_name_bit;

} // namespace

void encode_extracted(ByteWriter& out, const indexer::Extracted& ex) {
    out.pod(ex.key.content);
    out.u64(ex.key.extractor_version);
    const indexer::FactsSummary& s = ex.summary();
    out.str(s.language);
    out.u32(s.defs);
    out.u8(static_cast<std::uint8_t>(
        (s.unparsed ? unparsed_bit : 0U) | (s.syntax_errors ? syntax_errors_bit : 0U) |
        (s.tests ? tests_bit : 0U) | (s.named_tests ? named_tests_bit : 0U) |
        (s.sets_autoload ? sets_autoload_bit : 0U) | (s.provides ? provides_bit : 0U) |
        (s.found_by_no_name ? found_by_no_name_bit : 0U)));
    out.u32(s.package);
    out.str(ex.failure);
    out.str(ex.beside().words); // as they are: a scan asks every file's
    out.str(ex.beside().docs);
    out.str(ex.beside().prose);
    if (!ex.encoded_body().empty()) {
        out.str(ex.encoded_body()); // still the bytes it was read from: no decode
        return;
    }
    ByteWriter body;
    encode_body(body, ex.facts(), ex.digests());
    out.str(encode_cold_block(body.take()));
}

std::shared_ptr<const indexer::Extracted>
decode_extracted(ByteReader& in, std::shared_ptr<const void> keep, indexer::DecodeHealth* health) {
    analysis::extract::FactsKey key;
    key.content = in.pod<core::Hash128>();
    key.extractor_version = in.u64();
    indexer::FactsSummary summary;
    summary.language = std::string(in.str());
    summary.defs = in.u32();
    const auto bits = in.u8();
    if ((bits & ~summary_bits) != 0) {
        in.fail("summary flags " + std::to_string(bits) + " hold stray bits");
    }
    summary.unparsed = (bits & unparsed_bit) != 0;
    summary.syntax_errors = (bits & syntax_errors_bit) != 0;
    summary.tests = (bits & tests_bit) != 0;
    summary.named_tests = (bits & named_tests_bit) != 0;
    summary.sets_autoload = (bits & sets_autoload_bit) != 0;
    summary.provides = (bits & provides_bit) != 0;
    summary.found_by_no_name = (bits & found_by_no_name_bit) != 0;
    summary.package = in.u32();
    std::string failure(in.str());
    const indexer::Extracted::Beside beside{.words = in.str(), .docs = in.str(), .prose = in.str()};
    const std::string_view body = in.str();
    if (keep != nullptr) {
        return std::make_shared<indexer::Extracted>(key, std::move(summary), std::move(failure),
                                                    beside, body, std::move(keep), decode_body,
                                                    decode_surface, health);
    }
    auto decoded = decode_body(body);
    if (indexer::summarize(decoded.facts) != summary) {
        in.fail("the entry's summary disagrees with its facts");
    }
    return std::make_shared<indexer::Extracted>(
        key, std::move(decoded.facts), std::move(decoded.digests), std::move(failure), beside);
}

} // namespace ulsp::cache
