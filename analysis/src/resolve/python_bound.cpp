#include "analysis/resolve/python_bound.hpp"

#include <algorithm>
#include <map>
#include <ranges>
#include <set>
#include <string>
#include <tuple>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using extract::kNone;
using extract::Listed;
using extract::TopBinding;
using By = extract::TopBinding::By;

/// Whether a module, or a statement of it, binds a name.
enum class Binds : std::uint8_t {
    no,
    maybe, // an indented statement, a module that is not here
    surely,
};

/// Who asks for a name of a module.
enum class How : std::uint8_t {
    here,  // its own code
    taken, // `from pkg import run`: a file of the package too, which is then run
    star,
};

class Walk {
public:
    /// `from`: see python_bound().
    Walk(PythonModules& modules, PythonBound& out, std::uint32_t from = kNone)
        : modules_(modules), out_(out), from_(from) {}

    /// What `file` has by `name` for code that runs at `at`. `more`: something stands above in one
    /// of those that ask, so whether this one binds the name for sure matters.
    Binds of(FileId file, std::string_view name, std::uint32_t at, How how, bool more) {
        const auto* facts = modules_.facts(file);
        if (facts == nullptr || depth_ == kMost) {
            out_.valued = true;
            return Binds::maybe;
        }
        const auto [known, fresh] =
            asked_.try_emplace(std::tuple(file, std::string(name), at, how, more));
        if (!fresh) {
            led_back_ += known->second.led_back ? 1U : 0U;
            return known->second.has;
        }
        const auto before = led_back_;
        ++depth_;
        const auto has = statements(file, *facts, name, at, how, more);
        --depth_;
        known->second = {.has = has, .led_back = led_back_ != before};
        return has;
    }

    /// What import `row` of `file` takes by `item`; "": the module itself.
    void take(FileId file, const extract::FileFacts& facts, std::uint32_t row,
              std::string_view item) {
        const bool with_module = extract::runs_with_module(facts, row);
        auto spec = facts.str(facts.imports.spec[row]);
        out_.open.emplace_back(file, row);
        PythonModules::Called from;
        if (const auto cut = spec.rfind('.'); !item.empty()) {
            from = modules_.lead(file, row);
        } else if (cut == std::string_view::npos) {
            const auto module = modules_.lead(file, row);
            out_.unseen = out_.unseen || module.outside;
            add(module.modules);
            return;
        } else { // `import a.b as c` gives what `a` has by `b`
            item = spec.substr(cut + 1);
            spec = spec.substr(0, cut);
            from = modules_.lead(file, spec);
        }
        auto has = Binds::no;
        for (const auto each : from.modules) {
            has = std::max(has, read(file, each, item, with_module ? begin(facts, row) : kNone));
        }
        out_.unseen = out_.unseen || (from.outside && !from.modules.empty());
        if (has == Binds::surely && from.modules.size() == 1) {
            return;
        }
        PythonModules::Called beside; // of a folder with no `__init__.py`
        const auto package = [&](FileId each) { return modules_.is_package(each); };
        if (from.modules.empty() || !std::ranges::all_of(from.modules, package)) {
            const std::string joint = spec.ends_with('.') ? "" : ".";
            beside = modules_.lead(file, std::string(spec) + joint + std::string(item));
        }
        add(beside.modules);
        if (!beside.modules.empty()) {
            out_.unseen = out_.unseen || beside.outside;
        } else if (has == Binds::no) {
            (from.outside ? out_.unseen : out_.valued) = true;
        }
    }

    /// What `file` finds in `module` by `name` at `at`, a place at its top or kNone.
    Binds read(FileId file, FileId module, std::string_view name, std::uint32_t at) {
        const bool itself = module == file; // what stands above
        const auto has = of(module, name, itself ? at : kNone, How::taken, false);
        if (itself || at == kNone || modules_.facts(module) == nullptr) {
            return has;
        }
        if (bound_again(module, name)) {
            half_way(file, module, name, How::taken, false);
        }
        return has;
    }

private:
    static constexpr int kMost = 8; // modules on the way

    struct Asked {
        Binds has = Binds::maybe;
        /// It was asked again on the way to its own answer, as it is until that is there: it gives
        /// what the rest of whoever asked first gives.
        bool led_back = true;
    };

    static std::uint32_t begin(const extract::FileFacts& facts, std::uint32_t row) {
        return facts.imports.range[row].bytes.begin;
    }

    Binds statements(FileId file, const extract::FileFacts& facts, std::string_view name,
                     std::uint32_t at, How how, bool more) {
        auto all = modules_.bindings(file, name);
        const auto own = modules_.beside(file, name);
        for (std::uint32_t i = 0; !own.empty() && i < facts.imports.size(); ++i) {
            const auto run = modules_.run_by(file, i);
            if (std::ranges::find(run, own.front()) != run.end()) {
                const bool with_module = extract::runs_with_module(facts, i);
                all.push_back({.by = By::file,
                               .row = i,
                               .end = with_module ? facts.imports.range[i].bytes.end : kNone,
                               .sure = with_module && facts.imports.range[i].start_col == 0,
                               .begin = facts.imports.range[i].bytes.begin,
                               .column = facts.imports.range[i].start_col});
            }
        }
        std::erase_if(all, [at](const TopBinding& b) { return b.end != kNone && b.end > at; });
        extract::in_order(all);
        if (from_ != kNone && depth_ == 1) {
            modules_.arms(file, name).leave(all, from_);
        }
        auto has = Binds::no;
        const bool holds = // else each value is the one variable's
            std::ranges::any_of(all, [](const auto& b) { return b.by == By::definition; });
        bool named = false;
        auto last = all.size(); // from there on none is asked: this one ran for sure
        for (auto i = all.size(); i-- > 0 && has != Binds::surely;) {
            const auto back = led_back_;
            auto binds = Binds::surely;
            switch (const auto& by = all[i]; by.by) {
            case By::definition:
            case By::variable:
                if (!std::exchange(named, true)) {
                    name_all(file, all, holds);
                }
                define(file, name, by, holds);
                break;
            case By::value:
                (depth_ == 1 ? out_.given : out_.valued) = true;
                break;
            case By::file:
                add(own);
                binds = run_above(file, own.front(), name, std::span(all).first(i)) ? Binds::maybe
                                                                                    : Binds::surely;
                break;
            case By::import:
                take(file, facts, by.row, facts.str(facts.imports.exported_names[by.name]));
                break;
            case By::package:
                folder(file, facts, by.row);
                break;
            case By::star:
                binds = star(file, facts, by.row, name, more || i > 0);
                break;
            }
            if (!all[i].sure || led_back_ != back) {
                binds = std::min(binds, Binds::maybe);
            }
            has = std::max(has, binds);
            last = i;
        }
        if (own.empty()) {
            return has;
        }
        const auto ran = [](const TopBinding& b) { return b.by == By::file && b.sure; };
        const bool settled =
            has == Binds::surely && std::ranges::any_of(std::span(all).first(last + 1), ran);
        // Whoever is the first to import that file sets the name, wherever that is.
        if (settled || (how == How::here && at != kNone && !imports_by(facts, at))) {
            return has;
        }
        if (has == Binds::surely) {
            out_.perhaps.push_back(own.front());
        }
        add(own);
        return how == How::taken ? Binds::surely : std::max(has, Binds::maybe);
    }

    /// Whether an import may have run by `at`.
    static bool imports_by(const extract::FileFacts& facts, std::uint32_t at) {
        for (std::uint32_t i = 0; i < facts.imports.size(); ++i) {
            if (!extract::runs_with_module(facts, i) || facts.imports.range[i].bytes.end <= at) {
                return true;
            }
        }
        return false;
    }

    /// Whether an import no further down than the last of `above`, that is no By::file, may have
    /// run `own` before that bound the name.
    bool run_above(FileId file, FileId own, std::string_view name,
                   std::span<const TopBinding> above) {
        const auto reversed = above | std::views::reverse;
        const auto bound =
            std::ranges::find_if(reversed, [](const TopBinding& b) { return b.by != By::file; });
        if (bound == reversed.end()) {
            return false;
        }
        const auto before = modules_.halts(file, own, name);
        return !before.empty() && before.front() <= bound->end;
    }

    /// The functions and classes among `all`, or its variable's values where it `holds` none.
    void name_all(FileId file, const std::vector<TopBinding>& all, bool holds) {
        for (const auto& each : all) {
            if (each.by == (holds ? By::definition : By::variable)) {
                out_.defs.push_back({file, each.row});
            }
        }
    }

    /// `last` may be the last to bind the name, which `holds` a function or a class too.
    void define(FileId file, std::string_view name, const TopBinding& last, bool holds) {
        const auto [known, fresh] = defined_.try_emplace(std::pair(file, std::string(name)));
        out_.things += fresh ? 1U : 0U;
        auto& [by_definition, by_value] = known->second;
        by_definition = by_definition || holds;
        by_value = by_value || (last.by == By::variable && last.end != 0);
        // `run = wrap(run)` below `def run`, or above it in a module that is read to its half: what
        // that gives nobody here knows. `run: object` is nothing.
        if (by_definition && by_value) {
            out_.valued = true;
            if (last.by == By::variable) {
                out_.defs.push_back({file, last.row});
            }
        }
    }

    Binds star(FileId file, const extract::FileFacts& facts, std::uint32_t row,
               std::string_view name, bool more) {
        out_.open.emplace_back(file, row);
        const auto from = modules_.lead(file, row);
        out_.unseen = out_.unseen || from.outside;
        if (from.modules.empty()) {
            return Binds::maybe;
        }
        auto has = Binds::no;
        for (const auto each : from.modules) {
            if (modules_.facts(each) == nullptr) {
                out_.valued = true;
                has = std::max(has, Binds::maybe);
                continue;
            }
            const bool with_module = extract::runs_with_module(facts, row);
            if (each == file && with_module) {
                const auto binds = of(each, name, begin(facts, row), How::star, more);
                has = std::max(has, std::min(binds, Binds::maybe));
                continue;
            }
            const auto listed = lists(each, name);
            const auto all = modules_.bindings(each, name);
            const auto named = [](const TopBinding& b) { return b.by != By::star; };
            if (listed == Listed::no) {
                // Before it is read to its end it has no list, and gives all that it has, the files
                // of the package too that ran by then.
                if ((std::ranges::any_of(all, named) || !modules_.beside(each, name).empty()) &&
                    half_way(file, each, name, How::star, more, list_of(each))) {
                    has = std::max(has, Binds::maybe);
                }
                continue;
            }
            if (listed == Listed::nothing && name.starts_with('_')) {
                continue;
            }
            auto binds =
                of(each, name, kNone, listed == Listed::yes ? How::taken : How::star, more);
            if (listed == Listed::yes) {
                out_.valued = out_.valued || binds == Binds::no; // what its `__getattr__` gives
                binds = Binds::surely;
            } else if (listed == Listed::untold) {
                binds = std::min(binds, Binds::maybe);
            }
            if (((binds == Binds::surely && more) || bound_again(each, name)) &&
                half_way(file, each, name, How::star, more)) {
                binds = std::min(binds, Binds::maybe);
            }
            has = std::max(has, binds);
        }
        return from.outside || from.modules.size() > 1 ? Binds::maybe : has;
    }

    /// What the `__all__` of `file` says of the name, whichever that is: a star below its own list
    /// brings the one of a module that exports `__all__` as well.
    Listed lists(FileId file, std::string_view name) {
        const auto said = modules_.lists(file, name);
        return said != Listed::untold && given_a_list(file) ? Listed::untold : said;
    }

    bool given_a_list(FileId file) {
        const auto [known, fresh] = given_a_list_.try_emplace(file, false);
        if (!fresh) {
            return known->second;
        }
        std::set<FileId> met{file};
        std::vector<FileId> way{file};
        while (!way.empty()) {
            const auto by = way.back();
            way.pop_back();
            for (const auto row : modules_.stars_below_list(by)) {
                out_.open.emplace_back(by, row);
                for (const auto each : modules_.named(by, row)) {
                    if (modules_.facts(each) == nullptr || !met.insert(each).second) {
                        continue;
                    }
                    if (modules_.lists(each, "__all__") == Listed::yes) {
                        return known->second = true;
                    }
                    way.push_back(each); // which may hand on another's
                }
            }
        }
        return false;
    }

    /// Whether `file` has another by the name once it is read further: by a statement of its own,
    /// or for a file of the package.
    bool bound_again(FileId file, std::string_view name) {
        const auto all = modules_.bindings(file, name);
        return differs(all) || (!all.empty() && !modules_.beside(file, name).empty());
    }

    /// Where the plain `__all__` of `file` stands.
    std::uint32_t list_of(FileId file) {
        const auto all = modules_.bindings(file, "__all__");
        const auto own = std::ranges::find_if(all, [](auto& b) { return b.by != By::star; });
        return own == all.end() ? kNone : own->end;
    }

    /// Whether `file` may take `name` from `other` before that is read as far as `until`, or to its
    /// end, and what it has of it then.
    bool half_way(FileId file, FileId other, std::string_view name, How how, bool more,
                  std::uint32_t until = kNone) {
        auto halts = modules_.halts(other, file, name);
        std::erase_if(halts, [until](std::uint32_t halt) { return halt >= until; });
        if (halts.empty()) {
            return false;
        }
        const auto all = modules_.bindings(other, name);
        std::set<std::uint32_t> views; // between the same two statements it has the same
        for (const auto halt : halts) {
            std::uint32_t above = 0;
            for (const auto& each : all) {
                above = each.end <= halt ? each.end : above; // in their order
            }
            views.insert(above);
        }
        for (const auto view : views) {
            of(other, name, view, how, more);
        }
        return true;
    }

    /// `import shop.tills`: the name is `shop`, whichever file of it is imported.
    void folder(FileId file, const extract::FileFacts& facts, std::uint32_t row) {
        const auto spec = facts.str(facts.imports.spec[row]);
        const auto first = spec.substr(0, spec.find('.'));
        out_.open.emplace_back(file, row);
        if (const auto package = modules_.lead(file, first); !package.modules.empty()) {
            add(package.modules);
            out_.unseen = out_.unseen || package.outside;
        } else if (modules_.named(file, row).empty()) {
            out_.unseen = true;
        } else if (folders_.emplace(first).second) {
            ++out_.folders;
        }
    }

    void add(const std::vector<FileId>& files) {
        for (const auto file : files) {
            if (std::ranges::find(out_.modules, file) == out_.modules.end()) {
                out_.modules.push_back(file);
            }
        }
    }

    PythonModules& modules_;
    PythonBound& out_;
    std::map<std::tuple<FileId, std::string, std::uint32_t, How, bool>, Asked> asked_;
    /// The definitions of `name` in a file, and a value of its variable, that may be what it is.
    std::map<std::pair<FileId, std::string>, std::pair<bool, bool>> defined_;
    std::map<FileId, bool> given_a_list_;
    std::set<std::string, std::less<>> folders_;
    std::uint32_t from_;
    std::uint32_t led_back_ = 0; // how often somebody was asked again
    int depth_ = 0;
};

void finish(PythonBound& out) {
    std::ranges::sort(out.defs, {}, [](SymRef d) { return std::pair(d.file, d.def); });
    const auto twice = std::ranges::unique(out.defs);
    out.defs.erase(twice.begin(), twice.end());
    std::ranges::sort(out.open);
    const auto again = std::ranges::unique(out.open);
    out.open.erase(again.begin(), again.end());
}

/// The module that was asked first is not the one whose names those are.
void of_another(PythonBound& out) {
    out.valued = out.valued || std::exchange(out.given, false);
}

} // namespace

bool differs(const std::vector<TopBinding>& all) {
    return all.size() > 1 && !extract::of_one_sort(all);
}

PythonBound python_bound(PythonModules& modules, std::span<const FileId> files,
                         std::string_view name, std::uint32_t at, std::uint32_t from) {
    PythonBound out;
    Walk walk(modules, out, from);
    const auto how = at == kNone ? How::taken : How::here;
    for (const auto file : files) {
        out.sure = walk.of(file, name, at, how, false) == Binds::surely || out.sure;
    }
    finish(out);
    return out;
}

PythonBound python_taken(PythonModules& modules, FileId file, std::uint32_t row,
                         std::string_view item) {
    PythonBound out;
    const auto* facts = modules.facts(file);
    if (facts == nullptr) {
        out.valued = true;
        return out;
    }
    Walk(modules, out).take(file, *facts, row, item);
    out.sure = true;
    of_another(out);
    finish(out);
    return out;
}

PythonBound python_read(PythonModules& modules, FileId file, FileId module, std::string_view name,
                        std::uint32_t at) {
    PythonBound out;
    out.sure = Walk(modules, out).read(file, module, name, at) == Binds::surely;
    of_another(out);
    finish(out);
    return out;
}

} // namespace ulsp::analysis::resolve
