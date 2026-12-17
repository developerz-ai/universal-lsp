# frozen_string_literal: true

module GraphLite
  # One native handle's lifetime, apart from its wrapper so a finalizer can hold
  # it. The native release waits for the calls in flight on other threads: it
  # runs at close when there are none, else when the last one returns.
  class Lease
    attr_reader :address

    def initialize(address, destroy)
      @address = address
      @destroy = destroy
      @mutex = Mutex.new
      @in_flight = 0
      @closed = false
    end

    def closed? = @closed

    def borrow(owner)
      @mutex.synchronize do
        raise ClosedError, "#{owner} is closed" if @closed

        @in_flight += 1
      end
      @address
    end

    def give_back
      release = @mutex.synchronize do
        @in_flight -= 1
        @closed && @in_flight.zero?
      end
      ABI.call(@destroy, ABI::Address.new(@address)) if release
    end

    def close
      release = @mutex.synchronize do
        next false if @closed

        @closed = true
        @in_flight.zero?
      end
      ABI.call(@destroy, ABI::Address.new(@address)) if release
      nil
    end

    # The finalizer's release. Lock-free, because a finalizer may not take a
    # Mutex, and safely so: an unreachable owner has no call in flight and no
    # other closer.
    def abandon
      return if @closed

      @closed = true
      ABI.call(@destroy, ABI::Address.new(@address))
    end
  end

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
    def self.releaser(lease)
      proc { lease.abandon }
    end

    # Releases the handle once no call is using it. Safe to call more than once.
    def close = @lease&.close

    def closed? = @lease.nil? || @lease.closed?

    # A copy would be a second owner of one native handle, releasing it twice. Ruby
    # has already copied the finalizer by now: drop it, or collecting this refused
    # copy would release the handle under the original.
    def initialize_copy(_source)
      ObjectSpace.undefine_finalizer(self)
      raise TypeError, "#{self.class.name} owns a native handle and cannot be copied"
    end

    private

    # For ABI.call, which borrows the pointer for the length of one call.
    def lease
      @lease or raise ClosedError, "#{self.class.name} is closed"
    end

    def adopt(address)
      @lease = Lease.new(address, self.class::DESTROY)
      ObjectSpace.define_finalizer(self, Handle.releaser(@lease))
    end

    # Runs a `create(out**)`-shaped call and takes ownership of the result.
    def create(name, *arguments, **detail)
      out = ABI::Out.pointer
      GraphLite.call!(name, *arguments, out, **detail)
      adopt(out.unpack1("J"))
    end
  end

  # Refuses anything but a `kind` handle before it is marshalled as a pointer.
  def self.expect(value, kind, what, optional: false)
    return value if value.is_a?(kind) || (optional && value.nil?)

    raise TypeError, "#{what} must be a #{kind.name}, got #{value.class} (#{value.inspect})"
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
    ids = ids.to_a.dup
    ids.each do |id|
      unless id.is_a?(Integer) && ABI::RANGES[ABI::U64].cover?(id)
        raise RangeError, "#{id.inspect} is not an id in #{ABI::RANGES[ABI::U64]}"
      end
    end
    ids.pack("Q*")
  end
end
