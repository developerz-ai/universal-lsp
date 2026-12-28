# `ruby -r <this file> <a test file>`: writes the methods of RAN_ROOT that ran, each once, to a file of
# its own in RAN_LOG. Loaded first, so that its at_exit comes after the one that runs the tests.
require "json"
require "securerandom"

root = ENV.fetch("RAN_ROOT") + "/"
ran = {}
trace = TracePoint.new(:call) do |tp|
  (ran[tp.path] ||= {})[tp.lineno] ||= tp.method_id
end
trace.enable

at_exit do
  trace.disable
  places = ran.flat_map do |path, lines|
    next [] unless path.start_with?(root)
    lines.map { |line, name| [path.delete_prefix(root), line, name] }
  end
  File.write(File.join(ENV.fetch("RAN_LOG"), "#{SecureRandom.hex}.json"),
             JSON.generate(test: File.expand_path($0).delete_prefix(root), ran: places))
end
