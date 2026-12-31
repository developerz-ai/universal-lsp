#include "lsp/service.hpp"

#include "engine/core/path_encoding.hpp"
#include "engine/index/index_stats.hpp"
#include "engine/lsp/uri.hpp"
#include "lsp/method_reads.hpp"
#include "lsp/navigation.hpp"

#include <algorithm>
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

const MethodReads& reads_of(std::string_view method) {
    for (const MethodReads& row : method_reads) {
        if (row.method == method) {
            return row;
        }
    }
    throw core::InvariantError("lsp::reads_of", std::string(method) + " does not say what it reads",
                               "add it to method_reads (lsp/method_reads.hpp)");
}

rpc::MethodOptions options_of(std::string_view method, rpc::SerialKey serial) {
    return {rpc::Exec::worker, std::move(serial),
            reads_of(method).reads == Reads::every ? rpc::Shared::reads : rpc::Shared::untouched};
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

void Service::show_problems() {
    const std::scoped_lock lock(shown_mutex_);
    std::map<std::string, std::string> shown;
    for (const FolderPtr& folder : folders_.all()) {
        const auto before = shown_.find(folder->uri);
        std::string last = before == shown_.end() ? "" : before->second;
        const bool answers = folder->peek() != nullptr;
        std::string problem = folder->trouble();
        if (!problem.empty() && problem != last) {
            constexpr std::int64_t error = 1;
            constexpr std::int64_t warning = 2;
            rpc::MutDoc out;
            rpc::MutVal params = out.object();
            out.set(params, "type", out.integer(answers ? warning : error));
            out.set(params, "message", out.string("ulsp: " + problem));
            server().notify("window/showMessage", out, params);
        }
        // Nothing wrong is said by a workspace that answers, not by one that tries again.
        if (problem.empty() && !answers) {
            problem = std::move(last);
        }
        if (!problem.empty()) {
            shown.emplace(folder->uri, std::move(problem));
        }
    }
    shown_ = std::move(shown);
}

std::string Service::uri_for(const Folder& folder, std::string_view relative) const {
    const std::filesystem::path path = folder.root / core::path_from_utf8(relative);
    if (const ViewPtr open = documents_.find_path(path)) {
        return open->uri();
    }
    return path_to_uri(path);
}

std::vector<FolderPtr> Service::asked_of(std::string_view method,
                                         const rpc::JsonValue& params) const {
    std::vector<FolderPtr> folders = folders_.all();
    const auto only = [&](const rpc::JsonValue& uri) {
        std::erase_if(folders, [&](const FolderPtr& f) { return f->uri != uri.as_string(); });
    };
    if (!params.is_object()) {
        return folders;
    }
    if (const auto item = params.field("item"); item.present()) { // of a hierarchy
        only(item.require("data").require("folder"));
    } else if (params.field("textDocument").present()) {
        const ViewPtr view =
            documents_.view(params.require("textDocument").require("uri").as_string());
        const auto& path = view->path();
        const auto hit = path ? folders_.locate(*path) : std::nullopt;
        folders = hit ? std::vector<FolderPtr>{hit->folder} : std::vector<FolderPtr>{};
    } else if (params.field("folder").present()) {
        only(params.field("folder"));
    } else if (method == "ulsp/impact" && folders.size() > 1) {
        folders.resize(1);
    }
    return folders;
}

void Service::begin(const std::string& method, const rpc::RequestContext& context) {
    if (options_.on_request) {
        options_.on_request(method, context.stop());
    }
    context.throw_if_cancelled();
    folders_.retry_failed();
    show_problems();
}

Service::Subject Service::subject_at(const ViewPtr& view, std::uint32_t offset,
                                     const std::stop_token& stop) {
    const auto& facts = view->facts(stop);
    const auto cursor = cursor_at(*view, facts, offset);
    if (!cursor) {
        return Subject::no_name;
    }
    const auto local = local_at(view, facts, cursor->begin, stop);
    const bool its_own =
        local && !local->shared &&
        std::ranges::find(facts.params.span, local->declaration()) == facts.params.span.end();
    return its_own ? Subject::a_local : Subject::a_name;
}

void Service::refuse_lost(const std::vector<FolderPtr>& folders) const {
    for (const auto& [uri, path] : documents_.lost()) {
        const auto hit = path ? folders_.locate(*path) : std::nullopt;
        if (hit && std::ranges::find(folders, hit->folder) != folders.end()) {
            throw out_of_step(uri);
        }
    }
}

rpc::MutVal Service::within_claims(const std::string& method, rpc::RequestContext& context,
                                   const std::vector<FolderPtr>& folders,
                                   const std::function<Subject()>& subject,
                                   const WorkspaceHandler& handler) const {
    const auto refuse_what_lacks = [&](rpc::ErrorCode code, const auto& lacks) {
        for (const FolderPtr& folder : folders) {
            if (const std::string missing = lacks(*folder); !missing.empty()) {
                throw rpc::RpcError(code, method,
                                    "the index of " + folder->uri + " is not complete: " + missing,
                                    "ask again shortly, or wait with ulsp/settle");
            }
        }
    };
    const Claims claims = reads_of(method).claims;
    if (claims == Claims::all_there_is && subject() == Subject::a_name) {
        refuse_lost(folders);
        refuse_what_lacks(rpc::ErrorCode::request_failed, [&](const Folder& folder) {
            return folder.lacks_after_catching_up(context.stop());
        });
    }
    const rpc::MutVal answer = handler(context);
    if (claims == Claims::nothing || claims == Claims::all_there_is) {
        return answer;
    }
    if (yyjson_mut_is_null(answer) ||
        (yyjson_mut_is_arr(answer) && yyjson_mut_arr_size(answer) == 0)) {
        if (claims == Claims::what_it_finds_of_a_name && subject() == Subject::no_name) {
            return answer;
        }
        // Editors ask these by themselves, and show no message for this code.
        refuse_what_lacks(rpc::ErrorCode::content_modified,
                          [](const Folder& folder) { return folder.lacks(); });
    } else if (yyjson_mut_val* incomplete = yyjson_mut_obj_get(answer, "isIncomplete")) {
        const bool lacking = std::ranges::any_of(
            folders, [](const FolderPtr& folder) { return !folder->lacks().empty(); });
        yyjson_mut_set_bool(incomplete, lacking || yyjson_mut_get_bool(incomplete));
    }
    return answer;
}

void Service::add_document_request(rpc::Dispatcher& dispatcher, const std::string& method,
                                   std::optional<Tier> minimum, DocumentHandler handler) {
    dispatcher.add_request(
        method,
        [this, method, minimum, handler = std::move(handler)](rpc::RequestContext& context) {
            begin(method, context);
            const std::string_view uri =
                context.params().require("textDocument").require("uri").as_string();
            const ViewPtr view = documents_.view(uri);
            std::vector<FolderPtr> folders;
            if (const auto& path = view->path()) {
                if (const auto hit = folders_.locate(*path)) {
                    hit->folder->host->touch(); // even when the buffer alone answers
                    folders.push_back(hit->folder);
                }
            }
            if (minimum && !answers(view->language(), *minimum)) {
                return context.out().null(); // the language's plugin cannot answer this
            }
            return within_claims(
                method, context, folders,
                [&] {
                    return subject_at(view, request_offset(context, *view, encoding()),
                                      context.stop());
                },
                [&](rpc::RequestContext& c) { return handler(c, view); });
        },
        options_of(method, document_lane));
}

void Service::add_workspace_request(rpc::Dispatcher& dispatcher, const std::string& method,
                                    WorkspaceHandler handler) {
    dispatcher.add_request(
        method,
        [this, method, handler = std::move(handler)](rpc::RequestContext& context) {
            begin(method, context);
            return within_claims(
                method, context, asked_of(method, context.params()), [] { return Subject::a_name; },
                handler);
        },
        options_of(method, lane_if_named));
}

std::uint32_t request_offset(const rpc::RequestContext& context, const DocView& view,
                             text::PositionEncoding encoding) {
    return view.locator().offset(parse_position(context.params().require("position")), encoding);
}

} // namespace ulsp::lsp::detail
