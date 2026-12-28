#include "autoload.hpp"

#include "paths.hpp"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <span>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

char lower(char c) {
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

bool capital(char c) {
    return c >= 'A' && c <= 'Z';
}

/// `*` in `glob` is any part of `name`.
bool name_matches(std::string_view glob, std::string_view name) {
    const auto star = glob.find('*');
    if (star == std::string_view::npos) {
        return glob == name;
    }
    if (!name.starts_with(glob.substr(0, star))) {
        return false;
    }
    const auto rest = glob.substr(star + 1);
    for (auto at = star; at <= name.size(); ++at) {
        if (name_matches(rest, name.substr(at))) {
            return true;
        }
    }
    return false;
}

/// The same name by name: `app/*` is `app/models`, and no `app/models/shop`.
bool path_matches(std::string_view glob, std::string_view path) {
    for (;;) {
        const auto g = glob.find('/');
        const auto p = path.find('/');
        if (!name_matches(glob.substr(0, g), path.substr(0, p))) {
            return false;
        }
        if (g == std::string_view::npos || p == std::string_view::npos) {
            return g == p;
        }
        glob.remove_prefix(g + 1);
        path.remove_prefix(p + 1);
    }
}

bool below(std::string_view path, std::string_view directory) {
    return directory.empty() || (path.size() > directory.size() && path.starts_with(directory) &&
                                 path[directory.size()] == '/');
}

/// `path` without the names of `directory`, which it is below.
std::string_view after(std::string_view path, std::string_view directory) {
    return directory.empty() ? path : path.substr(directory.size() + 1);
}

/// What `glob`, the end of `directory`, stands behind: `rails` of `rails/app/models`.
std::optional<std::string_view> before_match(std::string_view directory, std::string_view glob) {
    auto cut = directory.size();
    for (auto names = std::ranges::count(glob, '/') + 1; names > 0; --names) {
        if (cut == std::string_view::npos) {
            return std::nullopt;
        }
        cut = cut == 0 ? std::string_view::npos : directory.rfind('/', cut - 1);
    }
    const auto base = cut == std::string_view::npos ? std::string_view{} : directory.substr(0, cut);
    return path_matches(glob, after(directory, base)) ? std::optional(base) : std::nullopt;
}

/// The directory a setting spells, below the application: `lib` of `#{config.root}/lib` and of
/// `(Rails.root, "lib")`, `app/api` of `("app", "api")`; empty: none is to be read there.
std::string directory_set(std::string_view text) {
    std::string out;
    if (text.starts_with('(')) { // what is quoted in it
        while (!text.empty()) {
            const auto open = text.find_first_of("\"'");
            if (open == std::string_view::npos) {
                break;
            }
            const auto close = text.find(text[open], open + 1);
            if (close == std::string_view::npos) {
                return {};
            }
            out += out.empty() ? "" : "/";
            out += text.substr(open + 1, close - open - 1);
            text.remove_prefix(close + 1);
        }
    } else {
        out = text;
    }
    if (out.starts_with("#{")) {
        const auto end = out.find('}');
        out.erase(0, end == std::string::npos ? out.size() : end + 1);
    }
    out.erase(0, out.find_first_not_of('/'));
    return out.find_first_of("*#{") == std::string::npos ? out : std::string{};
}

} // namespace

std::string spelled_alike(std::string_view path_or_constant) {
    std::string out;
    out.reserve(path_or_constant.size());
    for (std::size_t i = 0; i < path_or_constant.size(); ++i) {
        if (path_or_constant.substr(i).starts_with("::")) {
            out += '/';
            ++i;
        } else if (path_or_constant[i] != '_') {
            out += lower(path_or_constant[i]);
        }
    }
    return out;
}

namespace {

/// Whether spelled_alike() of both is one, without making either: every candidate of a constant
/// is asked, and most have another name from the first letters on.
bool same_spelling(std::string_view a, std::string_view b) {
    const auto next = [](std::string_view& left) {
        left.remove_prefix(std::min(left.find_first_not_of('_'), left.size()));
        if (left.empty()) {
            return '\0';
        }
        const bool scope = left.starts_with("::");
        const char letter = scope ? '/' : lower(left.front());
        left.remove_prefix(scope ? 2 : 1);
        return letter;
    };
    for (;;) {
        const auto letter = next(a);
        if (letter != next(b)) {
            return false;
        }
        if (letter == '\0') {
            return true;
        }
    }
}

/// `*.gemspec`: the file beside a library that has its name.
bool names_a_library(std::string_view part) {
    return part.starts_with('*') && part.find('/') == std::string_view::npos;
}

/// `aws` of `aws-sdk-s3`: a gem is named after the module it defines, `-` for each `::`.
std::string first_name(std::string_view library) {
    return spelled_alike(library.substr(0, library.find('-')));
}

} // namespace

bool Autoload::sets(std::string_view label) noexcept {
    return label == "autoload_root" || label == "autoload_ignore" || label == "library" ||
           label == "acronym";
}

Autoload::Settings Autoload::settings_of(const extract::FileFacts& facts) {
    Settings out;
    // Code that is shown and not run: a page with a `gem "stripe"` asks for none.
    const auto shown = [&](std::uint32_t at) {
        const auto next = std::ranges::upper_bound(facts.snippets, at, {}, &extract::Span::begin);
        return next != facts.snippets.begin() && at < std::prev(next)->end;
    };
    for (std::size_t i = 0; i < facts.literals.size(); ++i) {
        const auto label = facts.str(facts.literals.label[i]);
        if (!sets(label) || shown(facts.literals.range[i].bytes.begin)) {
            continue;
        }
        std::string value(facts.str(facts.literals.value[i]));
        if (label == "library") {
            out.libraries.push_back(std::move(value));
        } else if (label == "acronym") {
            out.acronyms.push_back(std::move(value));
        } else if (auto directory = directory_set(value); !directory.empty()) {
            (label == "autoload_root" ? out.roots : out.ignored).push_back(std::move(directory));
        }
    }
    return out;
}

Autoload::Change Autoload::set(FileId file, Settings settings) {
    Change out;
    const auto held = settings_.find(file);
    const auto was = held == settings_.end() ? Settings{} : std::move(held->second);
    out.roots = was.roots != settings.roots || was.ignored != settings.ignored ||
                was.acronyms != settings.acronyms;
    const auto gone_from = [&](const Settings& from, const Settings& to) {
        for (const auto& library : from.libraries) {
            if (std::ranges::find(to.libraries, library) == to.libraries.end()) {
                out.libraries.push_back(first_name(library));
            }
        }
    };
    gone_from(was, settings);
    gone_from(settings, was);
    if (settings.empty()) {
        settings_.erase(file);
    } else {
        settings_.insert_or_assign(file, std::move(settings));
    }
    return out;
}

bool Autoload::marks(std::string_view path) const {
    const auto name = paths::basename(path);
    const auto names = [&](std::string_view file) {
        return !file.empty() && name_matches(paths::basename(file), name);
    };
    return rules_ != nullptr &&
           (names(rules_->application) || std::ranges::any_of(rules_->parts, names));
}

bool Autoload::has_file(std::string_view directory, std::string_view glob) const {
    const auto whole = [&](std::string_view path) {
        return below(path, directory) && path_matches(glob, after(path, directory));
    };
    const auto matches = [&](FileId file) { return whole(files_.path(file)); };
    if (const auto name = paths::basename(glob); name.find('*') == std::string_view::npos) {
        return std::ranges::any_of(files_.by_basename(name), matches);
    }
    const auto in = paths::join(directory, paths::dirname(glob));
    return in && std::ranges::any_of(files_.in_dir(*in), matches);
}

const std::optional<std::string>& Autoload::application(std::string_view directory) {
    if (const auto known = applications_.find(directory); known != applications_.end()) {
        return known->second;
    }
    std::optional<std::string> found;
    if (has_file(directory, rules_->application)) {
        found = std::string(directory);
    } else if (!directory.empty()) {
        found = application(paths::dirname(directory));
    }
    return applications_.emplace(std::string(directory), std::move(found)).first->second;
}

const std::optional<std::string>& Autoload::gem(std::string_view directory) {
    if (const auto known = gems_.find(directory); known != gems_.end()) {
        return known->second;
    }
    std::optional<std::string> found;
    if (std::ranges::any_of(rules_->parts, [&](std::string_view part) {
            return names_a_library(part) && has_file(directory, part);
        })) {
        found = std::string(directory);
    } else if (!directory.empty()) {
        found = gem(paths::dirname(directory));
    }
    return gems_.emplace(std::string(directory), std::move(found)).first->second;
}

bool Autoload::in_anothers_tests(FileId file, FileId asking) {
    if (rules_ == nullptr || file == asking) {
        return false;
    }
    const auto path = files_.path(file);
    if (path.find("test/") == std::string_view::npos &&
        path.find("spec/") == std::string_view::npos) {
        return false; // most: no need to know whose it is
    }
    const auto its = gem(paths::dirname(path)); // a copy: the next call may move it
    if (!its) {
        return false;
    }
    const auto inside = after(path, *its);
    if (!inside.starts_with("test/") && !inside.starts_with("spec/")) {
        return false;
    }
    const auto& ours = gem(paths::dirname(files_.path(asking)));
    return ours && ours != its;
}

bool Autoload::owns_roots(std::string_view directory) {
    if (const auto known = owns_roots_.find(directory); known != owns_roots_.end()) {
        return known->second;
    }
    const bool owns = has_file(directory, rules_->application) ||
                      std::ranges::any_of(rules_->parts, [&](std::string_view part) {
                          return has_file(directory, part);
                      });
    owns_roots_.emplace(std::string(directory), owns);
    return owns;
}

void Autoload::read_settings() {
    if (settings_read_) {
        return;
    }
    settings_read_ = true;
    const auto ours = [&](std::string_view library) { // its source is in the workspace
        return std::ranges::any_of(rules_->parts, [&](std::string_view part) {
            return names_a_library(part) &&
                   !files_.by_basename(std::string(library) + std::string(part.substr(1))).empty();
        });
    };
    for (const auto& [file, settings] : settings_) {
        for (const auto& library : settings.libraries) {
            const auto dash = library.find('-');
            // `rack-session` opens the Rack that `rack` defines.
            if (!ours(library) && !ours(library.substr(0, dash))) {
                const bool whole = dash == std::string::npos;
                auto& named = libraries_[first_name(library)];
                named = std::max(named, whole ? Library::whole : Library::part);
            }
        }
        auto base = paths::dirname(files_.path(file));
        while (!base.empty() && !owns_roots(base)) {
            base = paths::dirname(base);
        }
        if (settings.roots.empty() || !owns_roots(base)) {
            continue;
        }
        for (const auto& root : settings.roots) {
            const auto directory = paths::join(base, root);
            if (!directory) {
                continue; // outside the workspace
            }
            SetRoot set{.directory = *directory, .base = std::string(base), .ignored = {}};
            for (const auto& ignored : settings.ignored) {
                if (auto path = paths::join(*directory, ignored)) {
                    set.ignored.push_back(std::move(*path));
                }
            }
            set_roots_.push_back(std::move(set));
        }
    }
}

std::optional<Autoload::Place> Autoload::place(std::string_view path) {
    read_settings();
    const auto name = path.substr(0, path.size() - rules_->suffix.size());
    const auto of = [&](std::string_view root, std::string_view base) {
        return Place{.name = spelled_alike(after(name, root)), .base = std::string(base)};
    };
    for (auto directory = paths::dirname(path);; directory = paths::dirname(directory)) {
        for (const auto& root : set_roots_) {
            if (root.directory == directory) {
                const bool out = std::ranges::any_of(root.ignored, [&](const std::string& each) {
                    return path == each || below(path, each);
                });
                return out ? std::nullopt : std::optional(of(directory, root.base));
            }
        }
        for (const auto& root : rules_->roots) {
            const auto base = before_match(directory, root);
            if (base && owns_roots(*base)) {
                return of(directory, *base);
            }
        }
        if (directory.empty()) {
            return std::nullopt;
        }
    }
}

bool Autoload::same_program(std::string_view base, std::string_view asking) {
    const auto of_asking = application(paths::dirname(asking)); // a copy: the next call
    const auto& of_base = application(base);                    // may move it
    // A gem's own repository has no application: what is below the gem is of it.
    return of_asking ? of_base == of_asking : !of_base && below(asking, base);
}

Autoload::Home Autoload::home(std::string_view constant, FileId file, FileId asking) {
    const auto path = files_.path(file);
    if (rules_ == nullptr || rules_->suffix.empty() || !path.ends_with(rules_->suffix)) {
        return Home::none;
    }
    auto known = places_.find(file);
    if (known == places_.end()) {
        known = places_.emplace(file, place(path)).first;
    }
    if (const auto& at = known->second) {
        const auto& [name, base] = *at;
        return same_spelling(name, constant) && same_program(base, files_.path(asking))
                   ? Home::autoloaded
                   : Home::none;
    }
    const auto name = path.substr(0, path.size() - rules_->suffix.size());
    const bool found = std::ranges::any_of(rules_->load_path, [&](std::string_view root) {
        if (root.empty()) {
            return same_spelling(name, constant);
        }
        std::size_t cut = 0; // behind as many names as the root has
        for (auto names = std::ranges::count(root, '/') + 1; names > 0; --names) {
            cut = name.find('/', cut + 1);
            if (cut == std::string_view::npos) {
                return false;
            }
        }
        return path_matches(root, name.substr(0, cut)) &&
               same_spelling(name.substr(cut + 1), constant);
    });
    return found ? Home::load_path : Home::none;
}

Autoload::Library Autoload::library(std::string_view constant) {
    if (rules_ == nullptr || settings_.empty()) {
        return Library::none;
    }
    read_settings();
    if (libraries_.empty()) {
        return Library::none;
    }
    const auto named = libraries_.find(spelled_alike(constant.substr(0, constant.find("::"))));
    return named == libraries_.end() ? Library::none : named->second;
}

std::string Autoload::with_acronyms(std::string_view constant) const {
    std::string out;
    for (std::size_t from = 0; from < constant.size();) {
        auto to = from + 1;
        while (to < constant.size() && !capital(constant[to])) {
            ++to;
        }
        auto word = constant.substr(from, to - from);
        for (const auto& [file, settings] : settings_) {
            const auto acronym =
                std::ranges::find_if(settings.acronyms, [&](std::string_view each) {
                    return std::ranges::equal(each, word,
                                              [](char a, char b) { return lower(a) == lower(b); });
                });
            if (acronym != settings.acronyms.end()) {
                word = *acronym;
                break;
            }
        }
        out += word;
        from = to;
    }
    return out;
}

void Autoload::clear_answers() {
    settings_read_ = false;
    set_roots_.clear();
    libraries_.clear();
    places_.clear();
    applications_.clear();
    owns_roots_.clear();
    gems_.clear();
}

} // namespace ulsp::analysis::resolve
