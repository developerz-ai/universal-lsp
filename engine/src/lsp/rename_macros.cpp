#include "lsp/rename_macros.hpp"

#include "analysis/extract/code_words.hpp"
#include "lsp/rename_local.hpp"
#include "lsp/type_imports.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <string_view>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::DefKind;
using analysis::extract::name_byte;

using Words = std::set<std::string, std::less<>>;

/// The names in `code`, but for the members of a value: `ret` of `p->ret` is no variable.
Words words_of(std::string_view code) {
    Words out;
    for (std::size_t i = 0; i < code.size();) {
        const auto begin = i;
        while (i < code.size() && name_byte(code[i])) {
            ++i;
        }
        if (i == begin) {
            ++i;
            continue;
        }
        const auto before = code.substr(0, begin);
        const bool member =
            before.ends_with("->") || (before.ends_with('.') && !before.ends_with("..."));
        if (!member && (code[begin] < '0' || code[begin] > '9')) {
            out.emplace(code.substr(begin, i - begin));
        }
    }
    return out;
}

/// The names in the text of the macro `name`, defined by `define`, its parameters left out.
Words text_of(std::string_view define, std::string_view name) {
    const auto at = define.find(name);
    auto rest = at == std::string_view::npos ? std::string_view{} : define.substr(at + name.size());
    Words parameters;
    if (rest.starts_with('(')) {
        const auto end = rest.find(')');
        parameters = words_of(rest.substr(0, end));
        rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end);
    }
    auto words = words_of(rest);
    for (const auto& parameter : parameters) {
        words.erase(parameter);
    }
    return words;
}

class Search {
public:
    Search(Service& service, const Symbol& symbol, const std::stop_token& stop)
        : service_(service), stop_(stop), own_(symbol.view), name_(local_of(symbol).meant().name),
          ctx_(context_of(service, *symbol.view, stop)) {}

    std::vector<std::string> from(std::string_view code) {
        ask(words_of(code));
        // Past this many macros it is not proven that none names it.
        constexpr std::size_t kMost = 1'000;
        while (!pending_.empty() && found_.empty()) {
            const auto word = std::move(pending_.back());
            pending_.pop_back();
            read(own_, word);
            if (ctx_.snap) {
                read_others(word);
            }
            if (read_ > kMost && found_.empty()) {
                found_.push_back(last_);
            }
        }
        std::ranges::sort(found_);
        return std::move(found_);
    }

private:
    void ask(const Words& words) {
        for (const auto& word : words) {
            if (asked_.insert(word).second) {
                pending_.push_back(word);
            }
        }
    }

    /// The macros called `word` that `view` defines.
    void read(const ViewPtr& view, std::string_view word) {
        const FileFacts& facts = view->facts(stop_);
        for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
            if (facts.defs.kind[d] != DefKind::macro || facts.str(facts.defs.name[d]) != word) {
                continue;
            }
            const auto span = facts.defs.range[d].bytes;
            const std::string_view text = view->text();
            const auto words = text_of(text.substr(span.begin, span.end - span.begin), word);
            ++read_;
            last_ = view->uri() + ":" +
                    std::to_string(std::ranges::count(text.substr(0, span.begin), '\n') + 1);
            if (words.contains(name_)) {
                found_.push_back(last_);
            } else {
                ask(words);
            }
        }
    }

    void read_others(const std::string& word) {
        const auto& t = ctx_.snap->symbols();
        std::set<std::string> paths;
        for_same_name_rows(*ctx_.snap, word, own_->language()->id(), [&](Row row) {
            if (t.kind[row] == analysis::graph::NodeKind::macro) {
                paths.insert(ctx_.snap->files()[ctx_.snap->row_file(row)]->path);
            }
            return true;
        });
        paths.erase(ctx_.relative);
        for (const auto& path : paths) {
            const auto [it, fresh] = views_.try_emplace(path);
            if (fresh) {
                it->second = source_view(service_, ctx_, path);
            }
            if (it->second) {
                read(it->second, word);
            }
        }
    }

    Service& service_;
    const std::stop_token& stop_;
    ViewPtr own_;
    std::string name_;
    Context ctx_;
    Words asked_;
    std::vector<std::string> pending_;
    std::map<std::string, ViewPtr> views_;
    std::size_t read_ = 0;
    std::string last_;
    std::vector<std::string> found_;
};

} // namespace

std::vector<std::string> macros_naming(Service& service, const Symbol& symbol,
                                       const std::stop_token& stop) {
    const auto* language = symbol.view->language();
    if (language == nullptr || (language->id() != "c" && language->id() != "cpp")) {
        return {};
    }
    const auto& local = local_of(symbol);
    const auto& scope = local.names->index().scopes()[local.meant().scope];
    return Search(service, symbol, stop)
        .from(std::string_view(symbol.view->text()).substr(scope.begin, scope.end - scope.begin));
}

} // namespace ulsp::lsp::detail
