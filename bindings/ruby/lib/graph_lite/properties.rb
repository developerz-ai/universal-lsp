# frozen_string_literal: true

module GraphLite
  VALUE_KIND = { int: 0, double: 1, bool: 2, string: 3 }.freeze

  SETTERS = {
    bool: :graph_lite_set_bool, int: :graph_lite_set_int,
    double: :graph_lite_set_double, string: :graph_lite_set_string
  }.freeze

  # The entry point in `setters` that stores `value`, and the value to pass.
  def self.setter_for(value, setters)
    case value
    when true, false then [setters[:bool], value ? 1 : 0]
    when Integer then [setters[:int], value]
    when Float then [setters[:double], value]
    when String then [setters[:string], value]
    else
      raise TypeError,
            "a property value is true, false, an Integer, a Float or a String; " \
            "got #{value.class} (#{value.inspect})"
    end
  end

  # Typed key/value properties. `kind` is :node or :edge.
  module Properties
    # Stores `value` under `key`; the Ruby class picks the value kind.
    def set_property(kind, owner, key, value)
      name, converted = GraphLite.setter_for(value, SETTERS)
      GraphLite.call!(name, address, kind_of(kind), owner, key, converted)
    end

    # :int, :double, :bool or :string.
    def property_kind(kind, owner, key)
      out = ABI::Out.i32
      GraphLite.call!(:graph_lite_property_kind, address, kind_of(kind), owner, key, out)
      VALUE_KIND.key(out.unpack1("l"))
    end

    # Reads a property in its Ruby class. A missing one raises NotFoundError.
    def get_property(kind, owner, key)
      case property_kind(kind, owner, key)
      when :int then read_property(:graph_lite_get_int, kind, owner, key, ABI::Out.i64, "q")
      when :double then read_property(:graph_lite_get_double, kind, owner, key, ABI::Out.f64, "d")
      when :bool then read_property(:graph_lite_get_bool, kind, owner, key, ABI::Out.i32, "l") == 1
      else read_string(kind_of(kind), owner, key)
      end
    end

    def remove_property(kind, owner, key)
      GraphLite.call!(:graph_lite_remove_property, address, kind_of(kind), owner, key)
    end

    private

    def kind_of(kind) = GraphLite.enum(KIND, kind, "kind")

    def read_property(name, kind, owner, key, out, format)
      GraphLite.call!(name, address, kind_of(kind), owner, key, out)
      out.unpack1(format)
    end

    def read_string(kind, owner, key)
      length = ABI::Out.usize
      status = ABI.call(:graph_lite_get_string, address, kind, owner, key, nil, 0, length)
      GraphLite.check(status, "graph_lite_get_string") unless status == STATUS[:buffer_too_small]
      buffer = "\0" * (length.unpack1("J") + 1)
      GraphLite.call!(:graph_lite_get_string, address, kind, owner, key, buffer, buffer.bytesize, length)
      buffer.byteslice(0, length.unpack1("J")).force_encoding(Encoding::UTF_8)
    end
  end
end
