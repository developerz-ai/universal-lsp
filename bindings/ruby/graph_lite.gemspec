# frozen_string_literal: true

Gem::Specification.new do |spec|
  spec.name = "graph_lite"
  spec.version = "0.2.1"
  spec.summary = "Ruby wrapper over the graph-lite C ABI (Fiddle, no compiled extension)"
  spec.authors = ["graph-lite contributors"]
  spec.license = "MIT"
  spec.required_ruby_version = ">= 3.1"
  spec.files = Dir["lib/**/*.rb"]
  spec.require_paths = ["lib"]
  spec.add_dependency "fiddle", ">= 1.1"
end
