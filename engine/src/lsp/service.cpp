#include "lsp/service.hpp"

#include "analysis/types/rules.hpp"
#include "engine/lsp/uri.hpp"

#include <set>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

session::Session& checked_workspaces(const IndexBackendOptions& options) {
    if (options.clock == nullptr || options.workspaces == nullptr) {
        throw core::InvariantError("lsp::make_index_backend", "no clock or no workspaces",
                                   "pass IndexBackendOptions::clock and ::workspaces");
    }
    return *options.workspaces;
}

} // namespace

std::string TokenCache::store(const std::string& uri, std::vector<std::uint32_t> data) {
    const std::scoped_lock lock(mutex_);
    std::string id = std::to_string(++next_);
    entries_.insert_or_assign(uri, Entry{id, std::move(data)});
    return id;
}

std::optional<TokenCache::Entry> TokenCache::get(const std::string& uri) const {
    const std::scoped_lock lock(mutex_);
    const auto found = entries_.find(uri);
    return found == entries_.end() ? std::nullopt : std::optional{found->second};
}

void TokenCache::forget(const std::string& uri) {
    const std::scoped_lock lock(mutex_);
    entries_.erase(uri);
}

Service::Service(IndexBackendOptions options)
    : options_(std::move(options)),
      documents_(
          [this](const std::optional<std::filesystem::path>& path)
              -> std::shared_ptr<const analysis::parse::LanguageRegistry> {
              if (!path) {
                  return nullptr;
              }
              const auto hit = folders_.locate(*path);
              return hit ? hit->folder->language_registry() : nullptr;
          },
          [this](const std::filesystem::path& path) {
              const auto hit = folders_.locate(path);
              return hit ? std::string(hit->folder->config.language(hit->relative)) : "";
          }),
      folders_(checked_workspaces(options_)) {}

LspServer& Service::server() const {
    if (server_ == nullptr) {
        throw core::InvariantError("lsp::Service", "no server attached",
                                   "LspServer calls Backend::register_methods first");
    }
    return *server_;
}

std::optional<Tier> Service::tier(const analysis::parse::Language* language) const {
    if (language == nullptr) {
        return std::nullopt;
    }
    // Type rules (analysis/types/rules.hpp) give typed hover and inlay hints
    // (T3); tags name definitions and references: enough for navigation (T2).
    const auto* rules = language->type_rules();
    if ((rules != nullptr && !rules->rules().nodes.empty()) ||
        analysis::types::has_builtin_type_rules(language->id())) {
        return Tier::semantics;
    }
    return language->grammar().tags_query.empty() ? Tier::syntax : Tier::structure;
}

std::vector<LanguageTier> Service::tiers() const {
    std::vector<LanguageTier> out;
    std::set<std::string> seen;
    const auto add = [&](const analysis::parse::LanguageRegistry& registry) {
        for (const auto& language : registry.languages()) {
            if (!seen.insert(std::string(language->id())).second) {
                continue;
            }
            const std::optional<Tier> t = tier(language.get());
            if (!t) {
                throw core::InvariantError("lsp::Service::tiers",
                                           "a registered language has no tier",
                                           "Service::tier answers every non-null language");
            }
            out.push_back({std::string(language->id()), *t});
        }
    };
    for (const auto& folder : folders_.all()) {
        if (const auto registry = folder->language_registry()) {
            add(*registry);
        }
    }
    add(documents_.builtin_registry());
    return out;
}

std::string Service::uri_for(const Folder& folder, std::string_view relative) const {
    const std::filesystem::path path = folder.root / std::filesystem::path(relative);
    if (const ViewPtr open = documents_.find_path(path)) {
        return open->uri();
    }
    return path_to_uri(path);
}

void Service::add_document_request(rpc::Dispatcher& dispatcher, const std::string& method,
                                   Tier minimum, DocumentHandler handler) {
    dispatcher.add_request(
        method,
        [this, method, minimum, handler = std::move(handler)](rpc::RequestContext& context) {
            if (options_.on_request) {
                options_.on_request(method, context.stop());
            }
            context.throw_if_cancelled();
            const std::string_view uri =
                context.params().require("textDocument").require("uri").as_string();
            const ViewPtr view = documents_.view(uri);
            if (const auto& path = view->path()) {
                if (const auto hit = folders_.locate(*path)) {
                    hit->folder->host->touch(); // even when the buffer alone answers
                }
            }
            const std::optional<Tier> have = tier(view->language());
            if (!have || *have < minimum) {
                return context.out().null(); // the language's plugin cannot answer this
            }
            return handler(context, view);
        },
        rpc::MethodOptions{rpc::Exec::worker, document_lane});
}

void Service::add_workspace_request(rpc::Dispatcher& dispatcher, const std::string& method,
                                    WorkspaceHandler handler) {
    dispatcher.add_request(
        method, [this, method, handler = std::move(handler)](rpc::RequestContext& context) {
            if (options_.on_request) {
                options_.on_request(method, context.stop());
            }
            context.throw_if_cancelled();
            return handler(context);
        });
}

std::uint32_t request_offset(const rpc::RequestContext& context, const DocView& view,
                             text::PositionEncoding encoding) {
    return view.locator().offset(parse_position(context.params().require("position")), encoding);
}

} // namespace ulsp::lsp::detail
