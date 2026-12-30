// What an Elixir module is named for: `Till.open(1)`, and the key of a struct, `%Till{cash: 1}`
// and the `till.cash` of a value that a pattern proved to be one. Whose it is, the module's whole
// name says, which `alias` gives. Of a value nothing proves, any struct may be meant.
#include "index/module_meanings.hpp"
#include "index/name_verdict.hpp"

#include <memory>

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

ModuleMeanings& FileNames::modules() const {
    if (!modules_) {
        modules_ = std::make_shared<ModuleMeanings>(
            snap_, file_, *facts_, text_,
            [this]() -> const std::vector<HandedAlias>& { return words_.aliases_handed(); });
    }
    return *modules_;
}

std::optional<std::uint32_t> FileNames::import_of_key(std::uint32_t begin,
                                                      std::uint32_t end) const {
    const auto import = language_->id() == "elixir" ? import_at(begin, end) : std::nullopt;
    if (!import ||
        !text_.substr(facts_->imports.range[*import].bytes.begin).starts_with("import")) {
        return std::nullopt; // `use Shop.Till, open: 1` gives a macro its options
    }
    const auto behind = text_.substr(end);
    const auto value =
        behind.starts_with(':') ? behind.find_first_not_of(" \t\r\n", 1) : std::string_view::npos;
    const bool arity = value != std::string_view::npos && behind[value] >= '0' &&
                       behind[value] <= '9'; // and not `only: [...]`
    return arity ? import : std::nullopt;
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
    // `%Till{}` where no alias is written: a `use` may bring the one of `Shop.Till`.
    return whole == module                 ? SiteMeaning::subject
           : module.ends_with("." + whole) ? SiteMeaning::open
                                           : SiteMeaning::other;
}

} // namespace ulsp::indexer
