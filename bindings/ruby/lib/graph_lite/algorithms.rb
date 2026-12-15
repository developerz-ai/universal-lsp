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
      packed = seeds.empty? ? nil : GraphLite.pack_ids(seeds)
      ids, scores, found = sized(:graph_lite_pagerank, 4) do |*buffers|
        ABI.call(:graph_lite_pagerank, self, filter, Float(damping), max_iterations,
                 Float(tolerance), packed, seeds.size, *buffers)
      end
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
      GraphLite.call!(:graph_lite_k_hop_count, self, filter,
                      GraphLite.enum(DIRECTION, direction, "direction"), GraphLite.pack_ids(starts),
                      starts.size, max_hops || ABI::UINT32_MAX, counts)
      counts.unpack("Q*")
    end

    private

    # Runs a per-node algorithm into buffers sized for the admitted nodes only.
    # The block makes one ABI call with (ids, values, capacity, count_out); the
    # first, with NULL buffers and capacity 0, is the ABI's size query and
    # computes nothing. Returns [ids, values, count].
    def sized(name, width)
      count = ABI::Out.u64
      status = yield nil, nil, 0, count
      unless status == STATUS[:buffer_too_small]
        GraphLite.check(status, name.to_s)
        return [nil, nil, 0]
      end
      capacity = count.unpack1("Q")
      ids = "\0" * (capacity * 8)
      values = "\0" * (capacity * width)
      GraphLite.check(yield(ids, values, capacity, count), name.to_s)
      [ids, values, count.unpack1("Q")]
    end

    def partition(name, filter, *leading)
      groups = ABI::Out.u64
      ids, labels, found = sized(name, 8) do |*buffers|
        ABI.call(name, self, filter, *leading, *buffers, groups)
      end
      pairs = found.zero? ? {} : ids.unpack("Q#{found}").zip(labels.unpack("Q#{found}")).to_h
      Partition.new(pairs, groups.unpack1("Q"))
    end
  end
end
