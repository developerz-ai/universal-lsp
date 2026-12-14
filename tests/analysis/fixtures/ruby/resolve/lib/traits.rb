module Traits
  # One includer, which names it by its path: `weight` is Crate's.
  module Weighed
    def heavy?; weight > 9; end
  end

  # Two includers. Depot (depot.rb) names it by its path, and its `cost` is not
  # written anywhere: Costs#cost is a guess.
  module Priced
    def dear?; cost > 9; end
  end

  module Costs
    def cost; 1; end
  end

  module Counted
    def tally; 2; end
  end

  module Loud
    def shout; 3; end
  end

  # Two definitions of one name, whichever branch runs.
  module Labels
    if defined?(ERB)
      define_method(:label) { "erb" }
    else
      def label; "plain"; end
    end

    def badge; label; end
  end

  class Crate
    include Costs
    include Priced
    include Traits::Weighed

    def weight; 5; end
  end

  # Crowd includes it, and so does a class with no name (depot.rb).
  module Sized
    def big?; size_of > 9; end
  end

  class Crowd
    include Sized

    def size_of; 10; end
  end

  # A named struct includes it like a class does.
  Tag = Struct.new(:text) do
    include Traits::Counted

    def total; tally; end
  end
end
