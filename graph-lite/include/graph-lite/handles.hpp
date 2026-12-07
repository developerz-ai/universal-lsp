// graph-lite C++ ergonomics: RAII owners for the filter, batch and cursor
// handles. Included by graph-lite.hpp — include that, not this. Header-only,
// implemented entirely in terms of graph-lite.h; exports nothing.
#ifndef GRAPH_LITE_HANDLES_HPP
#define GRAPH_LITE_HANDLES_HPP

#ifndef GRAPH_LITE_HPP
#error "include graph-lite.hpp, not graph-lite/handles.hpp"
#endif

#include <cstdint>
#include <initializer_list>
#include <memory>
#include <utility>
#include <vector>

namespace graph_lite {

namespace detail {

// Move-only ownership of one C handle, released by its C destroy function.
template <typename Handle, void (*Destroy)(Handle*)>
class Owned {
public:
    Owned() = default;

    explicit Owned(Handle* handle) noexcept : handle_(handle) {}

    ~Owned() { Destroy(handle_); }

    Owned(const Owned&) = delete;
    Owned& operator=(const Owned&) = delete;

    Owned(Owned&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}

    Owned& operator=(Owned&& other) noexcept {
        if (this != &other) {
            Destroy(handle_);
            handle_ = std::exchange(other.handle_, nullptr);
        }
        return *this;
    }

    [[nodiscard]] Handle* get() const noexcept { return handle_; }

private:
    Handle* handle_ = nullptr;
};

} // namespace detail

/// A tag-set filter (graph-lite/walk.h). Empty sets admit everything.
class Filter {
public:
    Filter() {
        graph_lite_filter* raw = nullptr;
        check(graph_lite_filter_create(&raw));
        owned_ = Owned(raw);
    }

    Filter(std::initializer_list<graph_lite_tag> node_tags,
           std::initializer_list<graph_lite_tag> edge_tags)
        : Filter() {
        for (const graph_lite_tag tag : node_tags)
            add_node_tag(tag);
        for (const graph_lite_tag tag : edge_tags)
            add_edge_tag(tag);
    }

    Filter& add_node_tag(graph_lite_tag tag) {
        check(graph_lite_filter_add_node_tag(owned_.get(), tag));
        return *this;
    }

    Filter& add_edge_tag(graph_lite_tag tag) {
        check(graph_lite_filter_add_edge_tag(owned_.get(), tag));
        return *this;
    }

    [[nodiscard]] const graph_lite_filter* handle() const noexcept { return owned_.get(); }

private:
    using Owned = detail::Owned<graph_lite_filter, graph_lite_filter_destroy>;
    Owned owned_;
};

/// Operations recorded off-graph and applied all or nothing (graph-lite/batch.h).
/// Record on any thread; ids for added entities come from
/// Graph::reserve_node_ids / reserve_edge_ids.
class Batch {
public:
    Batch() {
        graph_lite_batch* raw = nullptr;
        check(graph_lite_batch_create(&raw));
        owned_ = Owned(raw);
    }

    Batch& add_node(graph_lite_id id, graph_lite_tag tag) {
        check(graph_lite_batch_add_node(owned_.get(), id, tag));
        return *this;
    }

    Batch& add_edge(graph_lite_id id, graph_lite_id from, graph_lite_id to, graph_lite_tag tag) {
        check(graph_lite_batch_add_edge(owned_.get(), id, from, to, tag));
        return *this;
    }

    Batch& remove_node(graph_lite_id id) {
        check(graph_lite_batch_remove_node(owned_.get(), id));
        return *this;
    }

    Batch& remove_edge(graph_lite_id id) {
        check(graph_lite_batch_remove_edge(owned_.get(), id));
        return *this;
    }

    Batch& set_int(graph_lite_kind kind, graph_lite_id id, const char* key, int64_t value) {
        check(graph_lite_batch_set_int(owned_.get(), kind, id, key, value));
        return *this;
    }

    Batch& set_double(graph_lite_kind kind, graph_lite_id id, const char* key, double value) {
        check(graph_lite_batch_set_double(owned_.get(), kind, id, key, value));
        return *this;
    }

    Batch& set_bool(graph_lite_kind kind, graph_lite_id id, const char* key, bool value) {
        check(graph_lite_batch_set_bool(owned_.get(), kind, id, key, value ? 1 : 0));
        return *this;
    }

    Batch& set_string(graph_lite_kind kind, graph_lite_id id, const char* key, const char* value) {
        check(graph_lite_batch_set_string(owned_.get(), kind, id, key, value));
        return *this;
    }

    [[nodiscard]] uint64_t size() const noexcept { return graph_lite_batch_size(owned_.get()); }

    [[nodiscard]] const graph_lite_batch* handle() const noexcept { return owned_.get(); }

private:
    using Owned = detail::Owned<graph_lite_batch, graph_lite_batch_destroy>;
    Owned owned_;
};

/// An id cursor (graph-lite/walk.h): a copy taken at open, independent of
/// later writes. Obtain one from Graph::cursor.
class Cursor {
public:
    explicit Cursor(graph_lite_cursor* handle) noexcept : owned_(handle) {}

    /// The next id, or false at the end.
    [[nodiscard]] bool next(graph_lite_id& id) {
        const graph_lite_status status = graph_lite_cursor_next(owned_.get(), &id);
        if (status == GRAPH_LITE_ERR_END)
            return false;
        check(status);
        return true;
    }

    /// Every remaining id, in one copy.
    [[nodiscard]] std::vector<graph_lite_id> drain() {
        uint64_t count = 0;
        const graph_lite_status probe = graph_lite_cursor_drain(owned_.get(), nullptr, 0, &count);
        if (probe != GRAPH_LITE_ERR_BUFFER_TOO_SMALL)
            check(probe);
        std::vector<graph_lite_id> ids(count);
        if (count > 0)
            check(graph_lite_cursor_drain(owned_.get(), ids.data(), count, &count));
        return ids;
    }

private:
    detail::Owned<graph_lite_cursor, graph_lite_cursor_destroy> owned_;
};

} // namespace graph_lite

#endif // GRAPH_LITE_HANDLES_HPP
