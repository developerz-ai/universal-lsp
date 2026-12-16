#!/usr/bin/env bun
/**
 * Before the first minute of `bin/check --deep`: the language toolchains the SCIP
 * indexers read (scripts/lib/deep.ts). One that is missing stops the run here, with the
 * command that installs it, not an hour in.
 */
import { cli } from './lib/cli.ts';
import { run } from './lib/cmd.ts';
import { SCIP_RUST_TOOLCHAIN } from './lib/deep.ts';
import { fail, ok } from './lib/log.ts';

const PROBES: Array<{ argv: string[]; needs: string; fix: string }> = [
  { argv: ['npm', '--version'], needs: 'npm (Python, TypeScript)', fix: 'install Node.js' },
  { argv: ['go', 'version'], needs: 'go (chi)', fix: 'install Go 1.27 or newer' },
  {
    argv: ['javac', '-version'],
    needs: 'a JDK (javapoet)',
    fix: 'sudo apt install openjdk-21-jdk',
  },
  { argv: ['unzip', '-v'], needs: 'unzip (javapoet)', fix: 'sudo apt install unzip' },
  {
    argv: ['rustup', 'component', 'list', '--installed', '--toolchain', SCIP_RUST_TOOLCHAIN],
    needs: `Rust ${SCIP_RUST_TOOLCHAIN} with rust-src (ripgrep)`,
    fix: `rustup toolchain install ${SCIP_RUST_TOOLCHAIN} --profile minimal --component rust-src`,
  },
];

cli({
  usage: 'bun run scripts/deep-tools.ts',
  about: 'Check for the language toolchains bin/check --deep needs.',
});

const missing: string[] = [];
for (const { argv, needs, fix } of PROBES) {
  const [bin = ''] = argv;
  const probe = Bun.which(bin) === null ? undefined : await run(argv);
  const has = probe?.code === 0 && (bin !== 'rustup' || /^rust-src\b/m.test(probe.stdout));
  if (!has) missing.push(`${needs}. Fix: ${fix}`);
}
if (missing.length > 0) {
  fail(`bin/check --deep cannot score every language here:\n   ${missing.join('\n   ')}`);
  process.exit(1);
}
ok('every SCIP indexer has its toolchain');
