/**
 * The hover-latency suite measures a wall-clock p99 with every core indexing
 * (tests/engine/lsp/lsp_latency_test.cpp). Its registration must carry SERIAL:
 * under `ctest -j nproc` another suite beside it steals CPU and the measured
 * p99 becomes a property of the scheduler, not of the server (185 ms vs the
 * asserted 90 ms in bin/check). `ulsp_add_test` documents SERIAL exactly for
 * wall-clock budget assertions (tests/CMakeLists.txt).
 *
 * SCANNED: the one registration block in tests/engine/lsp/CMakeLists.txt.
 * Fix: add a bare `SERIAL` flag to that `ulsp_add_test(engine_lsp_latency_test …)`
 * call. Never loosen the 90 ms assertion to make a contended run pass.
 */
import { REPO_ROOT } from '../lib/git.ts';
import { type Finding, lines } from '../lib/guard.ts';

const PATH = 'tests/engine/lsp/CMakeLists.txt';
const SUITE = 'engine_lsp_latency_test';
const REGISTRATION = new RegExp(`^\\s*ulsp_add_test\\(\\s*${SUITE}\\b`);

export const name = 'wall-clock-test-serial';
export const describe = 'the wall-clock hover-latency suite runs alone under ctest';

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const text = await lines(`${root}/${PATH}`);
  const start = text.findIndex((line) => REGISTRATION.test(line));
  if (start === -1) {
    return [
      {
        file: PATH,
        line: 1,
        message:
          `${PATH} has no ulsp_add_test(${SUITE} …) call: the p99 budget would run ` +
          `unregistered or unserialised. Restore that registration with SERIAL. ` +
          `Guard: scripts/lint/wall-clock-test-serial.ts`,
      },
    ];
  }

  const block = text.slice(start).join('\n');
  const tokens = block.match(/#[^\n]*|"(?:\\.|[^"\\])*"|\[\[.*?\]\]|[()]|[^\s()#"]+/gs) ?? [];
  let depth = 0;
  for (const token of tokens) {
    if (token === '(') depth++;
    else if (token === ')' && --depth === 0) break;
    else if (depth === 1 && token === 'SERIAL') return [];
  }

  return [
    {
      file: PATH,
      line: start + 1,
      message:
        `ulsp_add_test(${SUITE}) measures a wall-clock p99 but omits SERIAL, so a parallel ` +
        `ctest run measures CPU contention instead of hover latency. Add a bare SERIAL flag to ` +
        `that registration (see tests/CMakeLists.txt); keep the 90 ms assertion. ` +
        `Guard: scripts/lint/wall-clock-test-serial.ts`,
    },
  ];
}
