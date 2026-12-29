// Whether a name that means a symbol is another name of it that is spelled like its own: `open()`
// where some module says `export { inner as open }`, or `pub use low as open;`. Whoever renames the
// symbol leaves that one, and with it all who have it from there.
#include "index/indexed_rust.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>

namespace ulsp::indexer {

using analysis::extract::DefKind;
using analysis::extract::kNone;
using analysis::extract::kWholeModule;

namespace {

/// Whether what stands before a name in an import statement, `low as` or `low:`, is what it is a
/// name for.
bool given_behind(std::string_view before) {
    before = before.substr(0, before.find_last_not_of(" \t\r\n") + 1); // npos + 1 is 0
    return before.ends_with(':') || before.ends_with(" as") || before.ends_with("\nas");
}

} // namespace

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
        auto module = enclosing(begin);
        while (module != kNone && facts_->defs.kind[module] != DefKind::module) {
            module = facts_->defs.parent[module];
        }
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
    const bool given = !import || given_behind(text_.substr(0, begin));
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
