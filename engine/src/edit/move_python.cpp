// Python's imports of a moved module. The name of a module is its path below a directory that
// Python searches, and which directories those are no file says: an import that is found below
// one is only ever written as another path below the same.
#include "edit/move_leads.hpp"
#include "edit/python_items.hpp"
#include "edit/python_letters.hpp"
#include "edit/python_roots.hpp"
#include "edit/python_statement.hpp"
#include "edit/python_uses.hpp"

#include <algorithm>

namespace ulsp::edit::detail {
namespace {

using analysis::extract::Span;

std::string slashed(std::string_view dotted) {
    std::string out(dotted);
    std::ranges::replace(out, '.', '/');
    return out;
}

std::string dotted(std::string_view path) {
    std::string out(path);
    std::ranges::replace(out, '/', '.');
    return out;
}

std::string under(std::string_view dir, std::string_view path) {
    return dir.empty() || path.empty() ? std::string(dir) + std::string(path)
                                       : std::string(dir) + "/" + std::string(path);
}

class PythonImport {
public:
    PythonImport(const analysis::extract::FileFacts& facts, std::uint32_t row,
                 std::string_view text, std::string_view importer, std::string_view after,
                 const Layouts& layouts, PythonUses& uses)
        : facts_(facts), text_(text), importer_(importer), importer_after_(after),
          layouts_(layouts), uses_(uses), spec_(facts.str(facts.imports.spec[row])),
          range_(facts.imports.range[row].bytes),
          taken_(analysis::resolve::taken_names(facts, row)),
          statement_(StatementReader(text, facts.imports.range[row].bytes).read()) {}

    PythonEdit run() {
        const bool read =
            said(statement_.module) == spec_ && (!statement_.from || !statement_.items.empty());
        if (!read || !find_base()) {
            out_.why = out_.why.empty() ? "it is written in a way that is not read here" : out_.why;
            return out_;
        }
        if (statement_.from) {
            from();
        } else {
            import();
        }
        if (!out_.why.empty()) {
            out_.edits.clear();
        }
        return out_;
    }

private:
    std::string_view said(Span span) const {
        return text_.substr(span.begin, span.end - span.begin);
    }

    bool relative() const { return spec_.starts_with('.'); }

    /// The file of module `path` in a layout, a package before a file of its name, as Python has
    /// it; empty: it has none.
    static std::string file_of(const analysis::resolve::ImportFiles& files, std::string_view path) {
        auto package = under(path, "__init__.py");
        if (files.has(package)) {
            return package;
        }
        auto module = std::string(path) + ".py";
        return !path.empty() && files.has(module) ? module : std::string{};
    }

    /// Where an absolute `spec` leads.
    Lead lead(std::string_view spec, std::span<const std::string_view> taken) const {
        return Leads::lead(layouts_.before,
                           {.language = "python",
                            .importer = importer_,
                            .spec = spec,
                            .taken = taken,
                            .facts = &facts_},
                           ImportStyle::python, false);
    }

    /// Where the module of the statement is, and below which directory its name is read.
    bool find_base() {
        if (relative()) {
            auto dir = std::string(directory_of(importer_));
            auto dots = std::min(spec_.find_first_not_of('.'), spec_.size());
            const auto rest = slashed(spec_.substr(dots));
            for (; dots > 1; --dots) {
                if (dir.empty()) {
                    return false;
                }
                dir = directory_of(dir);
            }
            climbed_ = dir;
            base_ = under(dir, rest);
            return true;
        }
        const auto was = lead(spec_, taken_);
        const auto& files = was.files;
        const auto first = spec_.substr(0, spec_.find('.'));
        const bool two = python_roots(files, spec_, taken_).size() > 1;
        if (two || was.perhaps) {
            out_.why = "it may be of " + files.front() + " or of " +
                       (two ? files.back()
                        : analysis::resolve::of_pythons_library(first)
                            ? "Python's own `" + std::string(first) + "`"
                            : "a `" + std::string(first) + "` that is not here") +
                       ", by where the program is started";
            return false;
        }
        for (const auto& file : files) {
            if (auto place = python_place(file, spec_, taken_)) {
                base_ = std::move(place->module);
                root_ = std::move(place->root);
                return true;
            }
        }
        return false;
    }

    /// Whether anything says that Python searches `root`, where this file's own package is: the
    /// package may be a part of a directory without an `__init__.py`, which is searched further up.
    bool is_searched(std::string_view root) const {
        return root.empty() || (root == "src" && searches_src(layouts_.root)) ||
               std::ranges::any_of(facts_.imports.spec, [&](const auto& ref) {
                   const auto spec = facts_.str(ref);
                   const auto found = spec.starts_with('.') ? Lead{} : lead(spec, {});
                   const auto roots = python_roots(found.files, spec, {});
                   return roots.size() == 1 && !found.perhaps &&
                          (roots.front() == root || now(roots.front()) == root);
               });
    }

    /// The directory that holds this file's outermost package, if Python searches it.
    std::optional<std::string> searched(const analysis::resolve::ImportFiles& files,
                                        std::string_view path) const {
        auto root = package_holder(files, path);
        return root && is_searched(*root) ? root : std::nullopt;
    }

    /// Whether an import can write `path`, a part of a module's; else `why` has it.
    bool can_say(std::string_view path) {
        if (may_be_respelled(path)) {
            out_.why = "`" + std::string(path) +
                       "` may be another name to Python, which reads one in its normal form (NFKC)";
            return false;
        }
        if (importable(path)) {
            return true;
        }
        out_.why = "`" + std::string(path) + "` is no name that Python can import";
        return false;
    }

    /// `path`, a module's, as this file says it from where it will be: like the statement does,
    /// else as Python allows. Empty: in no way that is certain, and `why` has it.
    std::string spelled(std::string_view path) {
        const auto own = directory_of(importer_after_);
        if (relative()) {
            const auto way = relative_to(own, path);
            std::size_t up = 0;
            std::string_view rest = way;
            while (rest == ".." || rest.starts_with("../")) {
                rest.remove_prefix(std::min<std::size_t>(rest.size(), 3));
                ++up;
            }
            std::string top(own);
            for (std::size_t i = 0; i < up; ++i) {
                top = directory_of(top);
            }
            // No relative import leaves the outermost package. The one there is says that it does
            // not start below the directory that its dots lead to.
            const auto climbed = path_after(layouts_.moves, climbed_);
            if (top == climbed || climbed.empty() || top.starts_with(climbed + "/") ||
                layouts_.after.has(under(top, "__init__.py"))) {
                return can_say(rest) ? std::string(up + 1, '.') + dotted(rest) : std::string{};
            }
        }
        const auto is_below = [&](const std::optional<std::string>& root) {
            return root && (root->empty() || path.starts_with(*root + "/"));
        };
        auto found = relative() ? searched(layouts_.after, importer_after_) : std::optional(root_);
        if (relative() && !is_below(found)) {
            found = searched(layouts_.before, importer_);
        }
        if (!is_below(found)) {
            out_.why = "`" + std::string(path) +
                       "` is not below a directory that this file is known to import from";
            return {};
        }
        const auto root = found.value_or("");
        if (path.empty()) {
            out_.why = "it is in no package there, and is imported by itself";
            return {};
        }
        // `import till` in a script is found beside it.
        if (!relative() && !root_.empty() && root_ == directory_of(importer_) && root_ != own) {
            out_.why = "it was found beside the file it is in, which stands elsewhere now";
            return {};
        }
        const auto below = path.substr(root.empty() ? 0 : root.size() + 1);
        if (!can_say(below)) {
            return {};
        }
        auto name = dotted(below);
        const auto first = name.substr(0, name.find('.'));
        if (analysis::resolve::of_pythons_library(first) &&
            first != spec_.substr(0, spec_.find('.'))) {
            out_.why = "`" + first + "` is a module of Python's own library";
            return {};
        }
        return name;
    }

    std::string now(std::string_view path) const { return path_after(layouts_.moves, path); }

    void replace(Span at, std::string with) {
        if (said(at) != with) {
            out_.edits.push_back({at.begin, at.end, std::move(with)});
        }
    }

    /// Whether Python gets to `file` by the path that it has after the move: a package hides a
    /// module of its name, and `core.py` all of a `core/` that has no `__init__.py`. Else `why`
    /// has it.
    bool is_found(const std::string& file) {
        const auto there = now(file);
        const auto path = module_path(there);
        const auto old = module_path(file);
        auto found = file_of(layouts_.after, path);
        for (auto dir = directory_of(path); found == there && !dir.empty();
             dir = directory_of(dir)) {
            auto module = file_of(layouts_.after, dir);
            const auto was = file_of(layouts_.before, dir); // a package, if it goes, hid the module
            const bool was_behind = old.starts_with(std::string(dir) + "/") && !was.empty() &&
                                    name_of(was) != "__init__.py";
            if (!module.empty() && name_of(module) != "__init__.py" && !was_behind) {
                found = std::move(module);
            }
        }
        if (found.empty() || found == there) {
            return true;
        }
        out_.why = "Python would find " + found + " by that name, and not " + there;
        return false;
    }

    /// Whether `from app import desk` is the module `path`, app/desk, after the move, which is
    /// `file` now: a `desk` that app/__init__.py binds to something else is taken before it. Else
    /// `why` has it.
    bool is_given(std::string_view path, std::string_view file) {
        const auto package = under(directory_of(path), "__init__.py");
        const auto name = name_of(path);
        const auto old = path_before(layouts_.moves, package);
        if (!layouts_.after.has(package) || !package_gives(layouts_, old, name, file)) {
            return true;
        }
        out_.why = package + " has a `" + std::string(name) +
                   "` of its own, which an import would take before the module";
        return false;
    }

    /// `from app import lamp, till`: each name is taken from where its file goes.
    void from() {
        const auto file = file_of(layouts_.before, base_);
        if (!file.empty() && !is_found(file)) {
            return;
        }
        const auto base = file.empty() ? now(base_) : module_path(now(file));
        std::vector<TakenItem> to;
        std::string module; // of the last one, as a path
        for (const auto& item : statement_.items) {
            const auto name = said(item.name);
            const auto was = name == "*" || package_gives(layouts_, file, name)
                                 ? std::string{}
                                 : file_of(layouts_.before, under(base_, name));
            const auto is = module_path(now(was));
            const bool stays = was.empty() || is == under(base, name);
            if (!stays && (!can_say(name_of(is)) || !is_found(was) || !is_given(is, was))) {
                return;
            }
            const auto its = stays ? base : std::string(directory_of(is));
            if (to.empty() || its != module) {
                module = its;
                to.push_back({spelled(module), {}, !stays});
                out_.named.emplace_back();
                if (auto package = module != base ? file_of(layouts_.after, module)
                                   : file.empty() ? std::string{}
                                                  : now(file);
                    !package.empty()) {
                    out_.named.back().push_back(std::move(package));
                }
            } else {
                to.push_back({to.back().module, {}, !stays});
            }
            if (!out_.why.empty()) {
                return;
            }
            if (!stays) {
                to.back().said = name_of(is);
                to.back().said += to.back().said == item.called ? "" : " as " + item.called;
            }
            // A name that no file was, for the package gives it or nobody did, has a file of that
            // name listed by the resolver all the same, once one goes there.
            if (auto listed = was.empty() ? file_of(layouts_.after, under(base, name)) : now(was);
                !listed.empty()) {
                out_.named.back().push_back(std::move(listed));
            }
        }
        for (auto& named : out_.named) {
            std::ranges::sort(named);
            named.erase(std::ranges::unique(named).begin(), named.end());
        }
        out_.edits = take_items(text_, range_, statement_, to);
    }

    /// `import app.till`: code below says `app.till.open()`, unless it is given another name.
    void import() {
        const auto file = file_of(layouts_.before, base_);
        const auto to = spelled(module_path(now(file)));
        if (file.empty() || !out_.why.empty() || !is_found(file)) {
            out_.why = out_.why.empty() ? "it names a directory" : out_.why;
            return;
        }
        out_.named.push_back({now(file)});
        if (to == spec_) {
            return;
        }
        if (statement_.renamed) {
            replace(statement_.module, to);
        } else if (spec_.find('.') == std::string_view::npos) {
            replace(statement_.module, to + " as " + std::string(spec_));
        } else {
            replace(statement_.module, to);
            out_.why = uses_.rename(statement_.module.begin, spec_, to, out_.edits);
        }
    }

    const analysis::extract::FileFacts& facts_;
    std::string_view text_;
    std::string_view importer_;
    std::string_view importer_after_;
    const Layouts& layouts_;
    PythonUses& uses_;
    std::string_view spec_;
    Span range_;
    std::vector<std::string_view> taken_;
    ImportStatement statement_;
    std::string base_;    // the module, as a path without an ending
    std::string root_;    // absolute: the directory it is read below
    std::string climbed_; // relative: the package its dots lead to
    PythonEdit out_;
};

} // namespace

PythonEdit python_edit(const analysis::extract::FileFacts& facts, std::uint32_t row,
                       std::string_view text, std::string_view importer, std::string_view after,
                       const Layouts& layouts, PythonUses& uses) {
    return PythonImport(facts, row, text, importer, after, layouts, uses).run();
}

} // namespace ulsp::edit::detail
