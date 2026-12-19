# SPDX-License-Identifier: BSD-2-Clause
# Origin: EmberBSD (AI-assisted). Check the export contract of libgcc_s.
require 'open3'

usage = 'Usage: libgcc-s-abi.rb LIBGCC_S amd64|aarch64 [LIBC [READELF]]'
abort usage unless (2..4).cover?(ARGV.length)
library, arch, libc, readelf = ARGV
readelf ||= 'readelf'
contract = File.expand_path('../../lib/libgcc_s/exports.' + arch.to_s, __dir__)
abort usage unless File.file?(contract)

run = lambda do |*arguments|
  output, status = Open3.capture2(readelf, *arguments)
  abort 'readelf failed: ' + arguments.join(' ') unless status.success?
  output
end

# Return [name, version, default version] rows of one direction of .dynsym.
symbols = lambda do |file, defined|
  run.call('--dyn-syms', '-W', file).each_line.filter_map do |line|
    fields = line.split
    next unless fields[0] =~ /\A\d+:\z/ && fields[7] && fields[4] != 'LOCAL'
    next if (fields[6] == 'UND') == defined || fields[6] == 'ABS'
    name, version = fields[7].split(/@@?/, 2)
    [name, version, fields[7].include?('@@'), fields[4]]
  end
end

expected = File.readlines(contract, chomp: true).reject { |l| l.empty? || l.start_with?('#') }
exported = symbols.call(library, true)
actual = exported.map { |name, version, default, _| "#{version} #{name}#{default ? '' : ' (not default)'}" }
failures = []
failures += (expected - actual).map { |row| 'missing: ' + row }
failures += (actual - expected).map { |row| 'not in the contract: ' + row }

# The library must load without extra libraries, as GCC libgcc_s does.
needed = run.call('-d', '-W', library).each_line.grep(/\(NEEDED\)/)
failures += needed.map { |line| 'unexpected dependency: ' + line.strip }

# The process supplies the other symbols, so libc must define all of them.
if libc
  provided = symbols.call(libc, true).map(&:first)
  symbols.call(library, false).each do |name, _, _, bind|
    failures << 'libc does not define: ' + name unless bind == 'WEAK' || provided.include?(name)
  end
end

abort failures.join("\n") unless failures.empty?
puts "libgcc_s #{arch}: #{expected.length} exports match the contract"
