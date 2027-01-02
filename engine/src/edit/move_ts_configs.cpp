#include "edit/move_path_users.hpp"
#include "edit/move_spelling.hpp"
#include "engine/core/beneath.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/edit/closed_places.hpp"

#include <yyjson.h>

#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <system_error>

namespace ulsp::edit::detail {
namespace {
namespace fs = std::filesystem;
using Doc = std::unique_ptr<yyjson_doc, decltype(&yyjson_doc_free)>;

struct Token {
    std::size_t begin;
    std::size_t end;
    std::size_t next; // first token outside this value
};

// yyjson validates the grammar. This walk only retains its original byte boundaries.
class Tokens {
public:
    explicit Tokens(std::string_view text) : text_(text) {}

    bool scan(std::size_t depth = 0) {
        if (depth == 64 || tokens.size() == 100'000) {
            return false;
        }
        skip();
        const auto index = tokens.size();
        const auto begin = at_++;
        tokens.push_back({begin, 0, 0});
        const char c = text_[begin];
        if (c == '[' || c == '{') {
            const char close = c == '[' ? ']' : '}';
            for (skip(); text_[at_] != close; skip()) {
                if (text_[at_] == ',' || text_[at_] == ':') {
                    ++at_;
                } else if (!scan(depth + 1)) {
                    return false;
                }
            }
            ++at_;
        } else if (c == '"') {
            while (text_[at_] != '"') {
                at_ += text_[at_] == '\\' ? 2U : 1U;
            }
            ++at_;
        } else {
            while (at_ < text_.size() &&
                   std::string_view(",]} /\t\r\n").find(text_[at_]) == std::string_view::npos) {
                ++at_;
            }
        }
        tokens[index] = {begin, at_, tokens.size()};
        return true;
    }

    char kind(std::size_t i) const { return text_[tokens[i].begin]; }

    std::string string(std::size_t i) const {
        const auto& token = tokens[i];
        const Doc doc(yyjson_read(text_.data() + token.begin, token.end - token.begin, 0),
                      yyjson_doc_free);
        const auto* val = doc ? yyjson_doc_get_root(doc.get()) : nullptr;
        return yyjson_is_str(val) ? std::string(yyjson_get_str(val), yyjson_get_len(val)) : "";
    }

    std::size_t line(std::size_t i) const {
        return static_cast<std::size_t>(
                   std::ranges::count(text_.substr(0, tokens[i].begin), '\n')) +
               1;
    }

    std::vector<Token> tokens;

private:
    void skip() {
        while (at_ < text_.size()) {
            if (std::string_view(" \t\r\n").find(text_[at_]) != std::string_view::npos) {
                ++at_;
            } else if (text_.substr(at_).starts_with("//")) {
                at_ = std::min(text_.find_first_of("\r\n", at_), text_.size());
            } else if (text_.substr(at_).starts_with("/*")) {
                at_ = text_.find("*/", at_ + 2) + 2;
            } else {
                return;
            }
        }
    }

    std::string_view text_;
    std::size_t at_ = 0;
};

std::string json_string(std::string_view text) {
    constexpr std::string_view hex = "0123456789abcdef";
    std::string out = "\"";
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
        } else if (byte < 32) {
            out += "\\u00";
            out += hex[byte >> 4U];
            out += hex[byte & 15U];
            continue;
        }
        out += c;
    }
    return out + '"';
}

class Configs {
public:
    Configs(PathUsers& users, analysis::resolve::ProjectConfig& before,
            analysis::resolve::ProjectConfig& after)
        : users_(users), before_(before), after_(after) {}

    bool visit(const std::string& path, std::size_t depth) {
        if (active_.contains(path) || depth == 16 || seen_.size() >= 4096 || users_.stopped()) {
            return users_.refuse(path, 1, "TypeScript config cycle or discovery bound reached");
        }
        if (!seen_.insert(path).second) {
            return true;
        }
        active_.insert(path);
        auto text = users_.read(path);
        if (!text) {
            return false;
        }
        const Doc doc(yyjson_read(text->data(), text->size(),
                                  YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS),
                      yyjson_doc_free);
        Tokens tokens(*text);
        if (!doc || !yyjson_is_obj(yyjson_doc_get_root(doc.get())) || !tokens.scan()) {
            return users_.refuse(path, 1, "cannot read the TypeScript config as bounded JSONC");
        }
        const auto now = users_.after(path);
        if (!destinations_.insert(now).second) {
            return users_.refuse(path, 1, "two TypeScript configs would occupy the same path");
        }
        const auto bad = [&](std::size_t i, std::string reason) {
            return users_.refuse(path, tokens.line(i), std::move(reason));
        };
        std::vector<TextEdit> edits;
        const auto replace = [&](std::size_t i, const std::string& value) {
            const auto& token = tokens.tokens[i];
            edits.push_back({static_cast<std::uint32_t>(token.begin),
                             static_cast<std::uint32_t>(token.end), json_string(value)});
        };
        std::string parent;
        const auto edge = [&](std::size_t i, bool extends) {
            if (tokens.kind(i) != '"') {
                return bad(i, "unsupported TypeScript config path syntax");
            }
            const auto value = tokens.string(i);
            if (value.find("${") != value.npos || value.find_first_of("*?") != value.npos) {
                return bad(i, "computed TypeScript config paths are not resolved");
            }
            if (extends && !value.starts_with("./") && !value.starts_with("../")) {
                return bad(i, "package or external TypeScript inheritance is not resolved");
            }
            const auto local = local_path(path, value);
            if (!local) {
                return bad(i, "TypeScript config path is not workspace-owned");
            }
            const auto matches = config_targets(*local, false);
            if (!matches || matches->size() != 1) {
                return bad(i, "TypeScript config path does not identify one local file");
            }
            const auto& target = *matches->begin();
            if (extends) {
                parent = target;
            }
            const auto moved = users_.after(target);
            auto value_after = value;
            if (moved != target || directory_of(now) != directory_of(path)) {
                value_after = relative_to(directory_of(now), moved);
                if (!value_after.starts_with("../")) {
                    value_after.insert(0, "./");
                }
                replace(i, value_after);
            }
            const auto local_after = local_path(now, value_after);
            const auto resolved = local_after ? config_targets(*local_after, true) : std::nullopt;
            if (!resolved || resolved->size() != 1 || *resolved->begin() != moved) {
                return bad(i, "TypeScript config path would not identify the same local file");
            }
            return visit(target, depth + 1);
        };
        const auto relevant = [&](std::string_view value, bool covers_children) {
            const auto special = value.find_first_of("*?$");
            const auto prefix = value.substr(0, special);
            const auto target = local_path(path, prefix.empty() ? "." : prefix);
            if (!target || directory_of(now) != directory_of(path)) {
                return true;
            }
            if (users_.after(*target) != *target) {
                return true;
            }
            const auto covered = [&](std::string_view file) {
                return file.starts_with(*target) &&
                       (target->empty() || file.substr(target->size()).starts_with('/'));
            };
            return (covers_children || special != value.npos) &&
                   std::ranges::any_of(users_.moves, [&](const PathMove& move) {
                       return covered(move.from) || covered(move.to) || move.to == *target;
                   });
        };
        const auto unsupported = [&](std::size_t i, bool covers_children) {
            if (tokens.kind(i) != '[') {
                return tokens.kind(i) == '"' && !relevant(tokens.string(i), covers_children)
                           ? true
                           : bad(i, "unsupported TypeScript path setting");
            }
            for (auto t = i + 1; t < tokens.tokens[i].next; t = tokens.tokens[t].next) {
                if (tokens.kind(t) != '"' || relevant(tokens.string(t), covers_children)) {
                    return bad(t, "unsupported TypeScript path setting");
                }
            }
            return true;
        };
        std::set<std::string> keys;
        for (std::size_t key = 1; key < tokens.tokens[0].next;) {
            const auto name = tokens.string(key);
            const auto i = key + 1;
            if (!keys.insert(name).second) {
                return bad(key, "duplicate TypeScript config key");
            }
            if (name == "extends" && !edge(i, true)) {
                return false;
            }
            if ((name == "files" || name == "include" || name == "exclude") &&
                !unsupported(i, name != "files")) {
                return false;
            }
            if (name == "references") {
                if (tokens.kind(i) != '[') {
                    return bad(i, "unsupported TypeScript references syntax");
                }
                for (auto item = i + 1; item < tokens.tokens[i].next;
                     item = tokens.tokens[item].next) {
                    if (tokens.kind(item) != '{') {
                        return bad(item, "unsupported TypeScript reference");
                    }
                    bool found = false;
                    for (auto k = item + 1; k < tokens.tokens[item].next;
                         k = tokens.tokens[k + 1].next) {
                        if (tokens.string(k) == "path") {
                            if (found) {
                                return bad(k, "duplicate TypeScript reference path");
                            }
                            if (!edge(k + 1, false)) {
                                return false;
                            }
                            found = true;
                        }
                    }
                    if (!found) {
                        return bad(item, "TypeScript reference has no path");
                    }
                }
            }
            if (name == "compilerOptions") {
                if (tokens.kind(i) != '{') {
                    return bad(i, "unsupported TypeScript compilerOptions syntax");
                }
                std::set<std::string> options;
                for (auto k = i + 1; k < tokens.tokens[i].next; k = tokens.tokens[k + 1].next) {
                    const auto option = tokens.string(k);
                    if (!options.insert(option).second) {
                        return bad(k, "duplicate TypeScript compiler option");
                    }
                    if ((option == "rootDirs" || option == "typeRoots" || option == "outDir" ||
                         option == "declarationDir" || option == "rootDir" ||
                         option == "outFile") &&
                        !unsupported(k + 1, option != "outFile")) {
                        return false;
                    }
                    if (option == "baseUrl" && !unsupported(k + 1, false)) {
                        return false;
                    }
                    if (option != "paths") {
                        continue;
                    }
                    if (tokens.kind(k + 1) != '{') {
                        return bad(k + 1, "unsupported TypeScript paths syntax");
                    }
                    std::set<std::string> aliases;
                    for (auto alias = k + 2; alias < tokens.tokens[k + 1].next;
                         alias = tokens.tokens[alias + 1].next) {
                        const auto array = alias + 1;
                        if (!aliases.insert(tokens.string(alias)).second ||
                            tokens.kind(array) != '[') {
                            return bad(array, "unsupported TypeScript alias targets");
                        }
                        for (auto t = array + 1; t < tokens.tokens[array].next;
                             t = tokens.tokens[t].next) {
                            const auto value = tokens.string(t);
                            const bool glob = value.ends_with("/*");
                            const auto prefix = value.substr(0, value.size() - (glob ? 2 : 0));
                            const auto target = local_path(path, prefix);
                            if (tokens.kind(t) != '"' || !target ||
                                prefix.find_first_of("*?$") != prefix.npos) {
                                if (tokens.kind(t) != '"' || relevant(value, false)) {
                                    return bad(t, "unsupported TypeScript alias target syntax");
                                }
                                continue;
                            }
                            if (users_.after(*target) != *target ||
                                directory_of(now) != directory_of(path)) {
                                // Path mappings with a baseUrl or inherited base may use a
                                // different origin. Do not guess when that origin is not this
                                // config's directory.
                                auto* opts = yyjson_obj_get(yyjson_doc_get_root(doc.get()),
                                                            "compilerOptions");
                                if (yyjson_obj_get(yyjson_doc_get_root(doc.get()), "extends") ||
                                    yyjson_obj_get(opts, "baseUrl")) {
                                    return bad(
                                        t, "cannot prove the base of this TypeScript alias target");
                                }
                                auto relative =
                                    relative_to(directory_of(now), users_.after(*target));
                                const auto spelling =
                                    dotted_like("./", relative) + (glob ? "/*" : "");
                                if (spelling != value) {
                                    replace(t, spelling);
                                }
                            }
                        }
                    }
                }
            }
            key = tokens.tokens[i].next;
        }
        std::ranges::sort(edits, {}, &TextEdit::begin);
        const auto rewritten = apply_edits(*text, edits);
        if (!before_.set_ts_document(path, *text, parent) ||
            !after_.set_ts_document(now, rewritten,
                                    parent.empty() ? parent : users_.after(parent))) {
            return bad(0, "cannot install the TypeScript config in the move layout");
        }
        if (!edits.empty()) {
            users_.plan.path_edits.push_back({path, std::move(*text), std::move(edits)});
        }
        active_.erase(path);
        return true;
    }

private:
    std::optional<std::set<std::string>> config_targets(const std::string& local,
                                                        bool after) const {
        std::set<std::string> matches;
        for (const auto& candidate :
             {local, local + ".json", (local.empty() ? "" : local + "/") + "tsconfig.json"}) {
            if (candidate.empty()) {
                continue;
            }
            std::set<std::string> origins;
            if (!after || users_.after(candidate) == candidate) {
                origins.insert(candidate);
            }
            if (after) {
                for (const auto& move : users_.moves) {
                    auto origin = path_after({{move.to, move.from}}, candidate);
                    if (origin != candidate && users_.after(origin) == candidate) {
                        origins.insert(std::move(origin));
                    }
                }
            }
            bool found = false;
            for (const auto& origin : origins) {
                const auto relative = core::path_from_utf8(origin);
                std::error_code ec;
                const auto kind = fs::symlink_status(users_.root / relative, ec).type();
                if (ec == std::errc::no_such_file_or_directory ||
                    ec == std::errc::not_a_directory) {
                    continue;
                }
                if (ec || (kind != fs::file_type::directory &&
                           (!core::stays_beneath(users_.root, relative) ||
                            !closed_place(users_.root, origin).empty() ||
                            kind != fs::file_type::regular || found))) {
                    return std::nullopt;
                }
                found |= kind == fs::file_type::regular;
            }
            if (found) {
                matches.insert(candidate);
            }
        }
        return matches;
    }

    static std::optional<std::string> local_path(std::string_view from, std::string_view value) {
        if (value.empty() || value.starts_with('/') ||
            value.find_first_of("\\:\0", 0, 3) != std::string_view::npos) {
            return std::nullopt;
        }
        return joined(directory_of(from), value);
    }

    PathUsers& users_;
    analysis::resolve::ProjectConfig& before_;
    analysis::resolve::ProjectConfig& after_;
    std::set<std::string> active_;
    std::set<std::string> seen_;
    std::set<std::string> destinations_;
};
} // namespace

bool read_ts_configs(PathUsers& users, const std::vector<std::string>& seeds,
                     analysis::resolve::ProjectConfig& before,
                     analysis::resolve::ProjectConfig& after) {
    Configs configs(users, before, after);
    for (const auto& path : seeds) {
        if (!configs.visit(path, 0)) {
            return false;
        }
    }
    return true;
}
} // namespace ulsp::edit::detail
