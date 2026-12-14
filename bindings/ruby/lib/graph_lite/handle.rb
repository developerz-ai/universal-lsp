# frozen_string_literal: true

module GraphLite
  # Ownership of one opaque C handle: released exactly once, never leaked.
  # Closes on #close, at the end of an `open` block, or at collection.
  class Handle
    # `Graph.open { |g| ... }` closes the handle when the block returns.
    def self.open(*arguments, **options)
      handle = new(*arguments, **options)
      return handle unless block_given?

      begin
        yield handle
      ensure
        handle.close
      end
    end

    # Built away from any instance so the finalizer cannot keep its owner alive.
    def self.releaser(address, destroy)
      proc { ABI.call(destroy, address) }
    end

    def close
      return unless @address

      ObjectSpace.undefine_finalizer(self)
      address = @address
      @address = nil
      ABI.call(self.class::DESTROY, address)
      nil
    end

    def closed? = @address.nil?

    # The raw pointer, for the ABI calls made on this handle's behalf.
    def address
      @address or raise ClosedError, "#{self.class.name} is closed"
    end

    private

    def adopt(address)
      @address = address
      ObjectSpace.define_finalizer(self, Handle.releaser(address, self.class::DESTROY))
    end

    # Runs a `create(out**)`-shaped call and takes ownership of the result.
    def create(name, *arguments, **detail)
      out = ABI::Out.pointer
      GraphLite.call!(name, *arguments, out, **detail)
      adopt(out.unpack1("J"))
    end
  end

  # Runs a caller-buffer id listing, growing the buffer to the size it asks for.
  # The block makes one ABI call with (buffer, capacity, count_out).
  def self.fill_ids(operation, capacity: 0, count: :u64)
    loop do
      buffer = capacity.zero? ? nil : ABI::Out.ids(capacity)
      count_out = ABI::Out.public_send(count)
      status = yield buffer, capacity, count_out
      needed = count_out.unpack1(count == :usize ? "J" : "Q")
      if status == STATUS[:buffer_too_small] && needed > capacity
        capacity = needed
        next
      end
      check(status, operation)
      return buffer ? buffer.unpack("Q#{needed}") : []
    end
  end

  # Packs node ids for an input array, refusing what would wrap.
  def self.pack_ids(ids)
    ids.each do |id|
      unless id.is_a?(Integer) && ABI::RANGES[ABI::U64].cover?(id)
        raise RangeError, "#{id.inspect} is not an id in #{ABI::RANGES[ABI::U64]}"
      end
    end
    ids.pack("Q*")
  end
end
