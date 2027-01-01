// What an Elixir module is named for: `Till.open(1)`, and the key of a struct, `%Till{cash: 1}`
// and the `till.cash` of a value that a pattern proved to be one. Whose it is, the module's whole
// name says, which `alias` gives. Of a value nothing proves, any struct may be meant.
#include "analysis/extract/file_facts.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "engine/index/queries.hpp"
#include "index/asked_arity.hpp"
#include "index/delegates.hpp"
#include "index/module_meanings.hpp"
#include "index/name_verdict.hpp"
#include "index/side_by_side.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

namespace ulsp::indexer {

using analysis::extract::FileFacts;
using analysis::extract::RefContext;

bool module_written(std::string_view text) {
    return (!text.empty() && text.front() >= 'A' && text.front() <= 'Z') ||
           text.substr(0, text.find('.')) == "__MODULE__";
}

bool elixir_key(const FileFacts& facts, std::uint32_t ref) {
    const auto context = facts.refs.context[ref];
    return facts.language == "elixir" && facts.refs.receiver[ref].length != 0 &&
           (context == RefContext::read || context == RefContext::write);
}

std::string_view struct_written(const FileFacts& facts, std::uint32_t ref) {
    const auto type = facts.str(facts.refs.receiver_type[ref]);
    const auto receiver = facts.str(facts.refs.receiver[ref]);
    return !type.empty() ? type : module_written(receiver) ? receiver : std::string_view{};
}

namespace {

/// Whether definition `row` is a function that can be given `passed` arguments; of an unknown
/// number any.
bool takes(const IndexSnapshot& snap, analysis::index::Row row, std::optional<unsigned> passed) {
    const auto kind = snap.symbols().kind[row];
    return (analysis::graph::callable(kind) || kind == analysis::graph::NodeKind::macro) &&
           (!passed ||
            can_take({&snap.files()[snap.row_file(row)]->extracted->surface(), snap.row_def(row)},
                     *passed));
}

bool subject_takes(const IndexSnapshot& snap, const NameSubject& subject,
                   std::optional<unsigned> passed) {
    return std::ranges::any_of(
        subject.parts(), [&](const SymbolPart& part) { return takes(snap, part.row, passed); });
}

/// Whether another function of its whole name does. `outside`: one that other modules can call.
bool another_takes(const IndexSnapshot& snap, const NameSubject& subject,
                   std::optional<unsigned> passed, bool outside) {
    return std::ranges::any_of(subject.of_whole_name(snap), [&](Row row) {
        const auto& defs = snap.files()[snap.row_file(row)]->extracted->surface().defs;
        return !subject.part(row) && takes(snap, row, passed) &&
               !(outside &&
                 defs.visibility[snap.row_def(row)] == analysis::extract::Visibility::private_);
    });
}

} // namespace

bool calls_another(const IndexSnapshot& snap, const NameSubject& subject, unsigned passed) {
    return analysis::extract::named_by_arity(subject.language) &&
           subject_takes(snap, subject, std::nullopt) && // else a type or a field
           !subject_takes(snap, subject, passed) && another_takes(snap, subject, passed, false);
}

ModuleMeanings& FileNames::modules() const {
    if (!modules_) {
        modules_ = std::make_shared<ModuleMeanings>(
            snap_, file_, *facts_, text_,
            [this]() -> const std::vector<HandedAlias>& { return words_.aliases_handed(); });
    }
    return *modules_;
}

namespace {

/// The number behind the key at bytes [begin, end) of `text`, 1 of `open: 1`; nothing for one that
/// is written another way, `0x2` or `1 + 1`.
std::optional<unsigned> number_of_key(NameSyntax& syntax, std::string_view text,
                                      std::uint32_t begin, std::uint32_t end) {
    const auto at = text.substr(end).starts_with(':') ? text.find_first_not_of(" \t\r\n", end + 1)
                                                      : std::string_view::npos;
    if (at == std::string_view::npos || text[at] < '0' || text[at] > '9') {
        return std::nullopt; // most keys, and no tree is asked of them
    }
    const auto value = syntax.value_of(begin, end);
    if (!value) {
        return std::nullopt;
    }
    const auto* last = value->text.data() + value->text.size();
    unsigned out = 0;
    const auto [read, error] = std::from_chars(value->text.data(), last, out);
    return error == std::errc() && read == last ? std::optional(out) : std::nullopt;
}

/// Where what is quoted from `at` on ends, the quote itself: `"a,b"`, `'a\'b'`.
std::size_t end_of_quoted(std::string_view text, std::size_t at) {
    const char quote = text[at++];
    while (at < text.size() && text[at] != quote) {
        at += text[at] == '\\' ? 2U : 1U;
    }
    return std::min(at, text.size());
}

/// How many types a typespec writes for the arguments of a function, whose name `behind` follows:
/// 2 of `(%{a: b, c: d}, (integer, atom -> any)) :: atom`, 0 where there are no parentheses.
std::optional<unsigned> types_written(std::string_view behind) {
    if (!behind.starts_with('(')) {
        return 0U;
    }
    unsigned depth = 0;
    unsigned commas = 0;
    bool any = false;
    for (std::size_t i = 0; i < behind.size(); ++i) {
        const char c = behind[i];
        const bool binary = c == '<' || c == '>'; // `<<_::8, _::_*8>>`
        if (binary && behind.substr(i + 1, 1) != std::string_view(&c, 1)) {
            continue; // of a `->`
        }
        i += binary ? 1U : 0U;
        if (c == '#') { // up to the end of the line
            i = std::min(behind.find('\n', i), behind.size());
        } else if (c == '"' || c == '\'') {
            i = end_of_quoted(behind, i);
            any = true;
        } else if (c == '(' || c == '[' || c == '{' || c == '<') {
            any = any || depth != 0;
            ++depth;
        } else if (c == ')' || c == ']' || c == '}' || c == '>') {
            if (--depth == 0) {
                return any ? commas + 1U : 0U;
            }
        } else if (c == ',') {
            commas += depth == 1 ? 1U : 0U;
        } else {
            any = any || (c != ' ' && c != '\t' && c != '\r' && c != '\n');
        }
    }
    return std::nullopt; // half typed
}

/// Whether what is called so names functions of its module by how many they take: `defoverridable
/// open: 1`, `@compile {:inline, open: 1}`.
bool names_functions(std::string_view called) {
    constexpr std::array<std::string_view, 4> known{"defoverridable", "@compile", "@dialyzer",
                                                    "@optional_callbacks"};
    return std::ranges::find(known, called) != known.end();
}

} // namespace

std::string_view NameSyntax::called_around(std::uint32_t begin, std::uint32_t end) {
    using analysis::parse::parent_of;
    using analysis::parse::type_of;
    const Tree* tree = covering(begin);
    if (tree == nullptr || !tree->tree) {
        return {};
    }
    TSNode call =
        ts_node_descendant_for_byte_range(ts_tree_root_node(tree->tree.get()), begin, end);
    while (!ts_node_is_null(call) && type_of(call) != "call") {
        call = parent_of(call);
    }
    if (ts_node_is_null(call)) {
        return {};
    }
    const TSNode sign = parent_of(call); // of `@compile`
    const auto from = ts_node_start_byte(type_of(sign) == "unary_operator" ? sign : call);
    return text_.substr(from, ts_node_end_byte(analysis::parse::field(call, "target")) - from);
}

std::optional<std::uint32_t> FileNames::import_of_key(std::uint32_t begin, std::uint32_t end) {
    const auto import = language_->id() == "elixir" ? import_at(begin, end) : std::nullopt;
    if (!import ||
        !text_.substr(facts_->imports.range[*import].bytes.begin).starts_with("import")) {
        return std::nullopt; // `use Shop.Till, open: 1` gives a macro its options
    }
    return number_of_key(syntax(), text_, begin, end) ? import // and not `only: [...]`
                                                      : std::nullopt;
}

std::optional<bool> FileNames::by_arity(const NameSubject& subject, std::uint32_t begin,
                                        std::uint32_t end) {
    const auto before = text_.substr(0, begin);
    const auto behind = text_.substr(end);
    const auto around = enclosing(begin);
    std::optional<unsigned> count;
    std::string module; // that has the function
    bool here = false;  // it is this file's
    bool callback = false;
    if (around != analysis::extract::kNone && before.ends_with(':')) {
        const auto range = facts_->defs.range[around].bytes;
        const auto [to, as] = delegated(text_.substr(range.begin, range.end - range.begin));
        const auto takes = analysis::extract::takes_of(*facts_, around);
        if (as.empty() || !takes || as.data() + 1 != behind.data() - subject.name.size()) {
            return std::nullopt;
        }
        bool sure = true;
        count = takes->most;
        module = modules().aliases().whole(to, begin, &sure);
        module = sure && !module.starts_with(ElixirAliases::unknown) ? module : std::string{};
    } else {
        // npos + 1 is 0
        const bool spec =
            before.substr(0, before.find_last_not_of(" \t\r\n") + 1).ends_with("@spec");
        count = spec ? types_written(behind) : number_of_key(syntax(), text_, begin, end);
        if (!count) {
            return std::nullopt;
        }
        if (const auto import = spec ? std::nullopt : import_of_key(begin, end)) {
            module = whole_spec(*import);
        } else {
            const auto word = spec ? std::string_view{} : syntax().called_around(begin, end);
            if (!(spec || names_functions(word)) || around == analysis::extract::kNone ||
                !analysis::extract::owns_members(facts_->defs.kind[around])) {
                return std::nullopt; // `[open: 1]`, or in a `quote` that another module gets
            }
            module = facts_->str(facts_->defs.qualified_name[around]);
            here = true;
            callback = word == "@optional_callbacks";
        }
    }
    const std::array own{snap_.graph().ref(subject.nodes.front()).row};
    if (module.empty() || arities(snap_, own).empty()) {
        return std::nullopt; // a module or a function of which the text does not say enough
    }
    auto rows = named_whole(snap_, subject.name, "elixir", module + "." + subject.name);
    keep_arity(snap_, *count, rows);
    std::erase_if(rows, [&](Row row) {
        const auto& defs = snap_.files()[snap_.row_file(row)]->extracted->surface().defs;
        const auto modifiers = defs.modifiers[snap_.row_def(row)];
        return ((modifiers & analysis::extract::modifier::abstract_) != 0) != callback ||
               (here && snap_.row_file(row) != file_);
    });
    const auto its = static_cast<std::size_t>(
        std::ranges::count_if(rows, [&](Row row) { return ours(subject, row); }));
    if (its != rows.size() || rows.empty()) {
        // What another module has of the name may be made by a macro, and is not here then.
        return its == 0 && (here || !rows.empty()) ? std::optional(false) : std::nullopt;
    }
    return true;
}

std::optional<SiteMeaning> FileNames::elixir_meaning(const NameSubject& subject,
                                                     std::uint32_t ref) const {
    const auto& refs = facts_->refs;
    if (subject.language != "elixir" || facts_->language != "elixir") {
        return std::nullopt;
    }
    const auto written = struct_written(*facts_, ref);
    if (subject.member != elixir_key(*facts_, ref)) {
        if (!subject.member) {
            return std::nullopt;
        }
        // `cash(t)`, `Till.cash(t)`, `@cash`; but `t.cash()` may be the key's.
        const bool value = refs.receiver[ref].length != 0 && written.empty();
        return value ? SiteMeaning::open : SiteMeaning::other;
    }
    if (!subject.member && (refs.context[ref] != RefContext::call ||
                            !module_written(facts_->str(refs.receiver[ref])))) {
        return std::nullopt; // no function a module is named for
    }
    bool sure = !written.empty();
    const auto whole = modules().aliases().whole(written, refs.range[ref].bytes.begin, &sure);
    if (!sure || whole.starts_with(ElixirAliases::unknown) ||
        subject.qualified.size() <= subject.name.size()) {
        return SiteMeaning::open;
    }
    const auto module = std::string_view(subject.qualified)
                            .substr(0, subject.qualified.size() - subject.name.size() - 1);
    if (whole == module &&
        subject_takes(snap_, subject, std::nullopt)) { // `apply(Till, :open, all)` may run `open/2`
        const auto passed = refs.passed(ref);
        const bool may = subject_takes(snap_, subject, passed);
        if (may != another_takes(snap_, subject, passed, true)) {
            return may ? SiteMeaning::subject : SiteMeaning::other;
        }
        return another_takes(snap_, subject, std::nullopt, true) ? SiteMeaning::open
                                                                 : SiteMeaning::subject;
    }
    // `%Till{}` where no alias is written: a `use` may bring the one of `Shop.Till`.
    return whole == module                 ? SiteMeaning::subject
           : module.ends_with("." + whole) ? SiteMeaning::open
                                           : SiteMeaning::other;
}

} // namespace ulsp::indexer
