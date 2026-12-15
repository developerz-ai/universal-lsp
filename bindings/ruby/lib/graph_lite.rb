# frozen_string_literal: true

# graph-lite for Ruby: a thin, complete wrapper over the C ABI.
#
# The shared library is loaded with Fiddle on first use -- from
# $GRAPH_LITE_LIBRARY when set, else by the platform loader -- or explicitly
# with GraphLite.load_library.
module GraphLite
end

require_relative "graph_lite/errors"
require_relative "graph_lite/abi"
require_relative "graph_lite/handle"
require_relative "graph_lite/properties"
require_relative "graph_lite/walks"
require_relative "graph_lite/algorithms"
require_relative "graph_lite/graph"
require_relative "graph_lite/batch"

module GraphLite
  def self.load_library(path = nil) = ABI.load(path)

  # [major, minor, patch] of the loaded library.
  def self.version
    parts = Array.new(3) { ABI::Out.i32 }
    ABI.call(:graph_lite_version, *parts)
    parts.map { |part| part.unpack1("l") }
  end

  def self.version_string = ABI.call(:graph_lite_version_string)

  # Raises VersionMismatchError unless the loaded library is exactly this version.
  def self.check_version(major, minor, patch)
    call!(:graph_lite_check_version, major, minor, patch)
  end

  # The on-disk format version the loaded library writes and accepts.
  def self.format_version = ABI.call(:graph_lite_format_version)

  # Human-readable text for a status code; never fails, even for an unknown one.
  def self.status_string(status) = ABI.call(:graph_lite_status_string, status)
end
