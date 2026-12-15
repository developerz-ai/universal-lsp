# frozen_string_literal: true

module GraphLite
  CURSOR_KIND = {
    nodes: 0, edges: 1, out_edges: 2, in_edges: 3, out_neighbors: 4, in_neighbors: 5
  }.freeze
  ORDER = { breadth_first: 0, depth_first: 1 }.freeze
  DIRECTION = { forward: 0, reverse: 1 }.freeze

  # A set of admitted node tags and admitted edge tags. Empty admits all.
  class Filter < Handle
    DESTROY = :graph_lite_filter_destroy

    def initialize(node_tags: [], edge_tags: [])
      super()
      create(:graph_lite_filter_create)
      node_tags.each { |tag| add_node_tag(tag) }
      edge_tags.each { |tag| add_edge_tag(tag) }
    end

    def add_node_tag(tag)
      GraphLite.call!(:graph_lite_filter_add_node_tag, self, tag)
      self
    end

    def add_edge_tag(tag)
      GraphLite.call!(:graph_lite_filter_add_edge_tag, self, tag)
      self
    end
  end

  # Yields ids from a handle whose next() ends with the END status.
  class IdStream < Handle
    include Enumerable

    # The next id, or nil at the end.
    def next_id
      out = ABI::Out.u64
      status = ABI.call(self.class::NEXT, self, out)
      return nil if status == STATUS[:end]

      GraphLite.check(status, self.class::NEXT.to_s)
      out.unpack1("Q")
    end

    # Yields every remaining id; without a block, returns an Enumerator.
    def each
      return to_enum(:each) unless block_given?

      while (id = next_id)
        yield id
      end
      self
    end
  end

  # Ids copied at open: independent of later changes to the graph.
  class Cursor < IdStream
    DESTROY = :graph_lite_cursor_destroy
    NEXT = :graph_lite_cursor_next

    def initialize(graph, kind, node = 0)
      super()
      GraphLite.expect(graph, Graph, "graph")
      create(:graph_lite_cursor_open, graph, GraphLite.enum(CURSOR_KIND, kind, "cursor kind"), node)
    end

    # Every remaining id as an Array, in one call.
    def drain
      GraphLite.fill_ids("graph_lite_cursor_drain") do |buffer, capacity, count|
        ABI.call(:graph_lite_cursor_drain, self, buffer, capacity, count)
      end
    end
  end

  # Node ids of a walk computed at open. Created by Graph#traverse.
  class Traversal < IdStream
    DESTROY = :graph_lite_traversal_destroy
    NEXT = :graph_lite_traversal_next

    def initialize(address)
      super()
      adopt(address)
    end

    # Only Graph#traverse makes one: a second wrapper would release the handle twice.
    private_class_method :new, :open

    # True when a depth or result limit cut the walk short.
    def partial?
      out = ABI::Out.i32
      GraphLite.call!(:graph_lite_traversal_partial, self, out)
      out.unpack1("l") == 1
    end
  end

  # Cursors, traversals and path queries on a graph handle.
  module Walks
    def cursor(kind, node = 0, &) = Cursor.open(self, kind, node, &)

    # Every node id / edge id, ascending.
    def nodes(&) = cursor(:nodes, &)
    def edges(&) = cursor(:edges, &)

    # Walks from `start`. Filter by one tag each, or by a Filter.
    def traverse(start, order: :breadth_first, direction: :forward, node_tag: nil, edge_tag: nil,
                 filter: nil, max_depth: nil, max_results: nil)
      Walks.refuse_both(filter, node_tag, edge_tag)
      out = ABI::Out.pointer
      head = [self, start, GraphLite.enum(ORDER, order, "order"), direction_of(direction)]
      tail = [max_depth || ABI::UINT64_MAX, max_results || ABI::UINT64_MAX, out]
      if filter
        GraphLite.call!(:graph_lite_traversal_open_filtered, *head, filter, *tail)
      else
        GraphLite.call!(:graph_lite_traversal_open, *head, *Walks.single_tags(node_tag, edge_tag), *tail)
      end
      Traversal.send(:new, out.unpack1("J"))
    end

    # One admissible path as an Array of node ids, or nil when there is none.
    def any_path(start, target, direction: :forward, node_tag: nil, edge_tag: nil)
      path(:graph_lite_any_path, start, target, direction_of(direction),
           *Walks.single_tags(node_tag, edge_tag))
    end

    # A path with the fewest edges, or nil when there is none.
    def shortest_path(start, target, direction: :forward, node_tag: nil, edge_tag: nil, filter: nil)
      Walks.refuse_both(filter, node_tag, edge_tag)
      if filter
        return path(:graph_lite_shortest_path_filtered, start, target, direction_of(direction),
                    filter)
      end

      path(:graph_lite_shortest_path, start, target, direction_of(direction),
           *Walks.single_tags(node_tag, edge_tag))
    end

    # The four single-tag filter arguments: flag, tag, flag, tag.
    def self.single_tags(node_tag, edge_tag)
      [node_tag ? 1 : 0, node_tag || 0, edge_tag ? 1 : 0, edge_tag || 0]
    end

    def self.refuse_both(filter, node_tag, edge_tag)
      GraphLite.expect(filter, Filter, "filter", optional: true)
      return unless filter && (node_tag || edge_tag)

      raise ArgumentError, "pass either filter: or node_tag:/edge_tag:, not both"
    end

    private

    def direction_of(direction) = GraphLite.enum(DIRECTION, direction, "direction")

    def path(name, *arguments)
      GraphLite.fill_ids(name.to_s, capacity: 16) do |buffer, capacity, count|
        ABI.call(name, self, *arguments, buffer, capacity, count)
      end
    rescue NoPathError
      nil
    end
  end
end
