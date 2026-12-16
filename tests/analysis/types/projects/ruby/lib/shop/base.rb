module Shop
  # What every service has: its memoized collaborators.
  class Base
    def audit
      @audit ||= Cache.new
    end

    def self.call(*args)
      new(*args).call
    end

    def call
      raise NotImplementedError
    end
  end
end
