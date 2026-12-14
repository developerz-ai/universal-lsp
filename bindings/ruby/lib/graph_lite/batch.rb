# frozen_string_literal: true

module GraphLite
  # An ordered list of writes recorded off-graph and applied all or nothing by
  # Graph#apply. Reusable after apply. Added ids must come from
  # Graph#reserve_node_ids / #reserve_edge_ids on the graph it is applied to.
  class Batch < Handle
    DESTROY = :graph_lite_batch_destroy
    SETTERS = {
      bool: :graph_lite_batch_set_bool, int: :graph_lite_batch_set_int,
      double: :graph_lite_batch_set_double, string: :graph_lite_batch_set_string
    }.freeze

    def initialize
      super
      create(:graph_lite_batch_create)
    end

    # Number of operations recorded.
    def size = ABI.call(:graph_lite_batch_size, address)

    def add_node(node, tag) = record(:graph_lite_batch_add_node, node, tag)

    def add_edge(edge, source, target, tag)
      record(:graph_lite_batch_add_edge, edge, source, target, tag)
    end

    def remove_node(node) = record(:graph_lite_batch_remove_node, node)
    def remove_edge(edge) = record(:graph_lite_batch_remove_edge, edge)

    # Records a property write; the Ruby class picks the value kind.
    def set_property(kind, owner, key, value)
      name, converted = GraphLite.setter_for(value, SETTERS)
      record(name, GraphLite.enum(KIND, kind, "kind"), owner, key, converted)
    end

    private

    def record(name, *arguments)
      GraphLite.call!(name, address, *arguments)
      self
    end
  end
end
