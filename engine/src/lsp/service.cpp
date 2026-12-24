#include "lsp/service.hpp"

#include "engine/core/path_encoding.hpp"
#include "engine/index/index_stats.hpp"
#include "engine/lsp/uri.hpp"
#include "lsp/method_reads.hpp"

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

/// The lane of the document a workspace request may name (`ulsp/impact`).
std::optional<std::uint32_t> lane_if_named(const rpc::JsonValue& params) {
    if (!params.is_object() || !params.field("textDocument").present()) {
        return std::nullopt;
    }
    return document_lane(params);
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
    : options_(std::move(options)), official_(analysis::parse::borrowed(session::languages(
                                        checked_workspaces(options_).registry().options().host))),
      documents_(
          [this](const std::optional<std::filesystem::path>& path) { return languages_of(path); },
          [this](const std::filesystem::path& path) {
              const auto hit = folders_.locate(path);
              return hit ? std::string(hit->folder->config->current()->language(hit->relative))
                         : "";
          }),
      folders_(checked_workspaces(options_).registry()) {}

rpc::MethodOptions options_of(std::string_view method, rpc::SerialKey serial) {
    for (const MethodReads& row : method_reads) {
        if (row.method == method) {
            return {rpc::Exec::worker, std::move(serial),
                    row.reads == Reads::every ? rpc::Shared::reads : rpc::Shared::untouched};
        }
    }
    throw core::InvariantError("lsp::options_of",
                               std::string(method) + " does not say what it reads",
                               "add it to method_reads (lsp/method_reads.hpp)");
}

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
    // One definition of depth for every front-end (ADR 0005).
    const std::string_view declared = indexer::declared_tier(*language);
    return declared == to_string(Tier::semantics)   ? Tier::semantics
           : declared == to_string(Tier::structure) ? Tier::structure
                                                    : Tier::syntax;
}

bool Service::answers(const analysis::parse::Language* language, Tier minimum) const {
    const std::optional<Tier> have = tier(language);
    // Names are enough to navigate by: a `syntax` language whose tags query names
    // definitions has them, its references being candidates.
    return have &&
           (*have >= minimum || (minimum == Tier::structure && !language->sources().tags.empty()));
}

std::vector<LanguageTier> Service::tiers() const {
    std::vector<LanguageTier> out;
    for (const auto& language : official_->languages()) {
        const std::optional<Tier> t = tier(language.get());
        if (!t) {
            throw core::InvariantError("lsp::Service::tiers", "a registered language has no tier",
                                       "Service::tier answers every non-null language");
        }
        out.push_back({std::string(language->id()), *t});
    }
    return out;
}

Languages Service::languages_of(const std::optional<std::filesystem::path>& path) const {
    if (path) {
        if (const auto hit = folders_.locate(*path); hit && hit->folder->host != nullptr) {
            try {
                return hit->folder->host->languages();
            } catch (const core::Error&) {
                // Its plugins do not load: the folder's index reports why and answers
                // nothing; its documents get the official languages meanwhile.
                return official_;
            }
        }
    }
    return official_;
}

std::string Service::uri_for(const Folder& folder, std::string_view relative) const {
    const std::filesystem::path path = folder.root / core::path_from_utf8(relative);
    if (const ViewPtr open = documents_.find_path(path)) {
        return open->uri();
    }
    return path_to_uri(path);
}

void Service::begin(const std::string& method, const rpc::RequestContext& context) {
    if (options_.on_request) {
        options_.on_request(method, context.stop());
    }
    context.throw_if_cancelled();
    folders_.retry_failed();
}

void Service::add_document_request(rpc::Dispatcher& dispatcher, const std::string& method,
                                   Tier minimum, DocumentHandler handler) {
    dispatcher.add_request(
        method,
        [this, method, minimum, handler = std::move(handler)](rpc::RequestContext& context) {
            begin(method, context);
            const std::string_view uri =
                context.params().require("textDocument").require("uri").as_string();
            const ViewPtr view = documents_.view(uri);
            if (const auto& path = view->path()) {
                if (const auto hit = folders_.locate(*path)) {
                    hit->folder->host->touch(); // even when the buffer alone answers
                }
            }
            if (!answers(view->language(), minimum)) {
                return context.out().null(); // the language's plugin cannot answer this
            }
            return handler(context, view);
        },
        options_of(method, document_lane));
}

void Service::add_workspace_request(rpc::Dispatcher& dispatcher, const std::string& method,
                                    WorkspaceHandler handler) {
    dispatcher.add_request(
        method,
        [this, method, handler = std::move(handler)](rpc::RequestContext& context) {
            begin(method, context);
            return handler(context);
        },
        options_of(method, lane_if_named));
}

std::uint32_t request_offset(const rpc::RequestContext& context, const DocView& view,
                             text::PositionEncoding encoding) {
    return view.locator().offset(parse_position(context.params().require("position")), encoding);
}

} // namespace ulsp::lsp::detail
