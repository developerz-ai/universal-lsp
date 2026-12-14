# frozen_string_literal: true

module GraphLite
  # `labels` maps each node id to its group's label (a node id); `count` is the
  # number of distinct groups.
  Partition = Struct.new(:labels, :count)

  # Whole-graph algorithms over the subgraph a filter admits. Run them on a
  # snapshot to compute beside a writer.
  module Algorithms
    # Scores by node id. `seeds` makes it personalized PageRank.
    def pagerank(filter: nil, damping: 0.85, max_iterations: 100, tolerance: 1e-6, seeds: [])
      capacity = node_count
      ids = result_buffer(capacity, 8)
      scores = result_buffer(capacity, 4)
      count = ABI::Out.u64
      GraphLite.call!(:graph_lite_pagerank, address, filter&.address, Float(damping), max_iterations,
                      Float(tolerance), seeds.empty? ? nil : GraphLite.pack_ids(seeds), seeds.size,
                      ids, scores, capacity, count)
      found = count.unpack1("Q")
      found.zero? ? {} : ids.unpack("Q#{found}").zip(scores.unpack("f#{found}")).to_h
    end

    # Each node's component, named by its smallest node id.
    def strongly_connected_components(filter: nil) = partition(:graph_lite_scc, filter)

    # As strongly connected, with edge direction ignored.
    def weakly_connected_components(filter: nil) = partition(:graph_lite_wcc, filter)

    # Communities by label propagation.
    def label_propagation(filter: nil, max_iterations: 100)
      partition(:graph_lite_label_propagation, filter, max_iterations)
    end

    # For each start, how many distinct nodes are within `max_hops` steps.
    # `max_hops: nil` is unbounded reach.
    def k_hop_count(starts, max_hops: nil, direction: :forward, filter: nil)
      return [] if starts.empty?

      counts = ABI::Out.ids(starts.size)
      GraphLite.call!(:graph_lite_k_hop_count, address, filter&.address,
                      GraphLite.enum(DIRECTION, direction, "direction"), GraphLite.pack_ids(starts),
                      starts.size, max_hops || ABI::UINT32_MAX, counts)
      counts.unpack("Q*")
    end

    private

    def result_buffer(capacity, width) = capacity.zero? ? nil : "\0" * (capacity * width)

    def partition(name, filter, *leading)
      capacity = node_count
      ids = result_buffer(capacity, 8)
      labels = result_buffer(capacity, 8)
      count = ABI::Out.u64
      groups = ABI::Out.u64
      GraphLite.call!(name, address, filter&.address, *leading, ids, labels, capacity, count, groups)
      found = count.unpack1("Q")
      pairs = found.zero? ? {} : ids.unpack("Q#{found}").zip(labels.unpack("Q#{found}")).to_h
      Partition.new(pairs, groups.unpack1("Q"))
    end
  end
end
