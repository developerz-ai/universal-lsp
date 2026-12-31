// Whether a name that means a symbol is another name of it that is spelled like its own: `open()`
// where some module says `export { inner as open }`, or `pub use low as open;`. Whoever renames the
// symbol leaves that one, and with it all who have it from there.
#include "index/indexed_rust.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>

namespace ulsp::indexer {

using analysis::extract::DefKind;
using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::extract::kWholeModule;

namespace {

/// The innermost module that definition `def` is or stands in, kNone for that of the file.
std::uint32_t module_of(const FileFacts& facts, std::uint32_t def) {
    while (def != kNone && facts.defs.kind[def] != DefKind::module) {
        def = facts.defs.parent[def];
    }
    return def;
}

} // namespace

std::optional<bool> FileNames::by_module_path(const NameSubject& subject, std::uint32_t begin) {
    const auto end = begin + static_cast<std::uint32_t>(subject.name.size());
    const auto behind = text_.find_first_not_of(" \t\r\n", end);
    const auto own = snap_.graph().ref(subject.nodes.front()).row;
    if (language_->id() != "rust" || subject.language != "rust" ||
        snap_.symbols().kind[own] != analysis::graph::NodeKind::module ||
        behind == std::string_view::npos || !text_.substr(behind).starts_with("::") ||
        import_at(begin, end)) {
        return std::nullopt;
    }
    const auto place = syntax().at(begin, end);
    const bool path = place.kind == Place::Kind::path;
    // A variable of the name beside it is none of a path's.
    const bool first = place.kind == Place::Kind::plain || place.kind == Place::Kind::local;
    if ((!path && !first) ||
        !std::ranges::all_of(place.receiver, [](char c) { return name_byte(c) || c == ':'; })) {
        return std::nullopt; // a comment, a string, `<Till as Opens>::`
    }
    const auto around = enclosing(begin);
    if (around != kNone && facts_->defs.kind[around] == DefKind::macro &&
        !place.receiver.starts_with("crate")) {
        return std::nullopt; // `title::text()` of a macro's text is found from where that is called
    }
    auto taken = rust().reached(snap_, file_, module_of(*facts_, around), begin,
                                std::string(place.receiver) + (path ? "::" : "") + subject.name);
    // `use title::title;` brings the function of that name too, which no path goes on from.
    std::erase_if(taken.defs, [&](const analysis::resolve::SymRef& ref) {
        const FileFacts& its =
            ref.file == file_ ? *facts_ : snap_.files()[ref.file]->extracted->surface();
        return ref.def != kNone && !analysis::extract::owns_members(its.defs.kind[ref.def]);
    });
    const auto has = of_rust(subject, taken);
    if (has != Has::subject) {
        return has == Has::another ? std::optional(false) : std::nullopt;
    }
    return std::ranges::none_of(taken.defs, [&](const analysis::resolve::SymRef& ref) {
        return std::ranges::find(taken.renamed, ref) != taken.renamed.end();
    });
}

bool FileNames::by_another_name(const NameSubject& subject, std::uint32_t begin) {
    const auto& refs = facts_->refs;
    const auto import = import_at(begin, begin + static_cast<std::uint32_t>(subject.name.size()));
    const auto ref = import ? std::nullopt : reference(subject.name, begin);
    if (subject.member || (!import && !ref)) {
        return false;
    }
    const auto receiver = ref ? facts_->str(refs.receiver[*ref]) : std::string_view{};
    bool renamed = false;
    bool by_its_name = false; // some way there
    const auto add = [&](std::uint32_t file, std::uint32_t def, bool another) {
        if (std::ranges::any_of(subject.parts(), [&](const SymbolPart& part) {
                return snap_.row_file(part.row) == file && snap_.row_def(part.row) == def;
            })) {
            (another ? renamed : by_its_name) = true;
        }
    };
    if (language_->id() == "rust") {
        if (ref && !receiver.empty() && refs.receiver_is_path[*ref] == 0) {
            return false; // a member of some value
        }
        const auto module = module_of(*facts_, enclosing(begin));
        const auto path = std::string(receiver) + (receiver.empty() ? "" : "::") + subject.name;
        const auto taken = import ? by_path(subject, *import, begin)
                                  : rust().reached(snap_, file_, module, begin, path);
        for (const auto& each : taken.defs) {
            add(each.file, each.def, std::ranges::find(taken.renamed, each) != taken.renamed.end());
        }
        return renamed && !by_its_name;
    }
    if (!is_script(language_->id())) {
        return false;
    }
    // `kit` of `kit.open()`, the name of a bare one.
    const auto first =
        receiver.empty() ? std::string_view(subject.name) : receiver.substr(0, receiver.find('.'));
    auto rest = std::string(receiver.substr(std::min(first.size(), receiver.size())));
    if (!receiver.empty()) { // `.open`
        rest = rest.append(".").append(subject.name).substr(1);
    }
    const auto rows = import ? std::vector{*import} : binding(first, begin);
    if (rows.size() != 1) {
        return false;
    }
    const auto& imports = facts_->imports;
    std::string_view before; // `as` of `{ low as open }`, `:` of `{ low: open }`
    if (import) {
        const auto statement = imports.range[*import].bytes.begin;
        before = last_token(text_.substr(statement, begin - statement), false);
    }
    const bool given = !import || before == "as" || before == ":";
    for (std::uint32_t k = 0; k < imports.bound_count[rows.front()]; ++k) {
        const auto at = imports.first_bound[rows.front()] + k;
        const auto item = exported_item(*facts_, rows.front(), at);
        const auto bound = facts_->str(imports.bound_names[at]);
        const bool anew = gives_another(item, bound); // `import { low as open }`
        if (given ? bound != first : item != first && (bound != first || anew)) {
            continue;
        }
        const Exports through = rest.empty() ? exported(rows.front(), at)
                                             : ScriptExports(snap_, words_.root())
                                                   .of(*facts_, file_, rows.front(),
                                                       item.empty() ? kWholeModule : item, rest);
        for (const auto& each : through.found) {
            add(each.first, each.second,
                through.renamed.contains(each) || (given && anew && rest.empty()));
        }
    }
    return renamed && !by_its_name;
}

} // namespace ulsp::indexer
