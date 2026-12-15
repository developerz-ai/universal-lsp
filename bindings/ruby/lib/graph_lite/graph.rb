# frozen_string_literal: true

module GraphLite
  KIND = { node: 0, edge: 1 }.freeze

  def self.enum(table, value, what)
    table.fetch(value) do
      raise ArgumentError, "#{what} is one of #{table.keys.map(&:inspect).join(', ')}; got #{value.inspect}"
    end
  end

  # A property graph. One writer; share a #snapshot between threads.
  class Graph < Handle
    include Properties
    include Walks
    include Algorithms

    DESTROY = :graph_lite_graph_destroy

    def initialize
      super
      create(:graph_lite_graph_create)
    end

    # Opens a saved file as a new graph. Errors carry #offset.
    def self.load(path)
      offset = ABI::Out.u64
      out = ABI::Out.pointer
      status = ABI.call(:graph_lite_load, path.to_s, out, offset)
      GraphLite.check(status, "graph_lite_load", offset: offset.unpack1("Q"))
      wrap(out.unpack1("J"))
    end

    # Takes ownership of a handle the library just returned. Private: a second
    # wrapper around a pointer that already has an owner would release it twice.
    def self.wrap(address)
      graph = allocate
      graph.send(:adopt, address)
      graph
    end
    private_class_method :wrap

    # Writes the graph to `path` atomically; returns the file size in bytes.
    def save(path)
      offset = ABI::Out.u64
      status = ABI.call(:graph_lite_save, self, path.to_s, offset)
      GraphLite.check(status, "graph_lite_save", offset: offset.unpack1("Q"))
      offset.unpack1("Q")
    end

    def add_node(tag) = read_u64(:graph_lite_add_node, tag)

    # Removes a node, its incident edges and their properties.
    def remove_node(node) = GraphLite.call!(:graph_lite_remove_node, self, node)

    def node_tag(node) = read_u64(:graph_lite_node_tag, node)

    def add_edge(source, target, tag) = read_u64(:graph_lite_add_edge, source, target, tag)

    def remove_edge(edge) = GraphLite.call!(:graph_lite_remove_edge, self, edge)

    # Returns [source, target, tag].
    def edge_info(edge)
      source = ABI::Out.u64
      target = ABI::Out.u64
      tag = ABI::Out.u64
      GraphLite.call!(:graph_lite_edge_info, self, edge, source, target, tag)
      [source, target, tag].map { |out| out.unpack1("Q") }
    end

    def node_count = ABI.call(:graph_lite_node_count, self)
    def edge_count = ABI.call(:graph_lite_edge_count, self)

    # Ids of the edges leaving / entering a node, ascending.
    def out_edges(node) = list(:graph_lite_out_edges, node, count: :usize)
    def in_edges(node) = list(:graph_lite_in_edges, node, count: :usize)

    def out_degree(node) = read_u64(:graph_lite_node_out_degree, node)
    def in_degree(node) = read_u64(:graph_lite_node_in_degree, node)

    # Neighbor node ids, in unspecified order.
    def out_neighbors(node) = list(:graph_lite_node_out_neighbors, node)
    def in_neighbors(node) = list(:graph_lite_node_in_neighbors, node)

    # Footprint estimate in bytes.
    def memory_usage = read_u64(:graph_lite_graph_memory_usage)

    # A read-only graph frozen now. It may outlive this graph; close it too.
    def snapshot
      out = ABI::Out.pointer
      GraphLite.call!(:graph_lite_snapshot, self, out)
      snapshot = Graph.send(:wrap, out.unpack1("J"))
      return snapshot unless block_given?

      begin
        yield snapshot
      ensure
        snapshot.close
      end
    end

    # Reserves `count` consecutive ids for a batch; returns them as a Range.
    def reserve_node_ids(count) = reserve(:graph_lite_reserve_node_ids, count)
    def reserve_edge_ids(count) = reserve(:graph_lite_reserve_edge_ids, count)

    # Applies a batch, all or nothing. A refusal carries #batch_index.
    def apply(batch)
      GraphLite.expect(batch, Batch, "batch")
      index = [ABI::UINT64_MAX].pack("Q")
      status = ABI.call(:graph_lite_batch_apply, self, batch, index)
      refused = index.unpack1("Q")
      refused = nil if refused == ABI::UINT64_MAX
      GraphLite.check(status, "graph_lite_batch_apply", batch_index: refused)
      self
    end

    def compaction_debt
      out = ABI::Out.f64
      GraphLite.call!(:graph_lite_compaction_debt, self, out)
      out.unpack1("d")
    end

    # Builds a compacted base on the calling thread; the next write installs it.
    def compact = GraphLite.call!(:graph_lite_compact, self)

    private

    def read_u64(name, *arguments)
      out = ABI::Out.u64
      GraphLite.call!(name, self, *arguments, out)
      out.unpack1("Q")
    end

    def list(name, node, count: :u64)
      GraphLite.fill_ids(name.to_s, count: count) do |buffer, capacity, count_out|
        ABI.call(name, self, node, buffer, capacity, count_out)
      end
    end

    def reserve(name, count)
      first = read_u64(name, count)
      first...(first + count)
    end
  end
end
