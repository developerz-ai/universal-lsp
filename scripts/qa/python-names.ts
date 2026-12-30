/**
 * `bin/qa python-names [worlds] [--seed S]`: what a name of a Python module means, held to what
 * Python says.
 *
 * Which statement binds a name last is a rule with many cases: a star below a definition, two
 * modules that import each other, a file of a package that is called as a function in it. Cases
 * thought of one at a time missed the next one, in three reviews in a row. So small projects are
 * drawn by a seed: a package with an `__init__.py` and three modules, a second one with a namesake,
 * and a file that uses them, each of up to three statements that may bind one of two names. Python
 * runs each of them, whichever module the program imports first, with and without what a library
 * may have, and tells which definition every call ran. The same files are indexed.
 *
 * A certain edge to a definition that some run did not reach is wrong. So is no edge at all, where
 * a run did reach one of the project's. The command exits 1 for either, and names the project. It
 * runs no code but what it wrote itself.
 */
import { mkdirSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { fail, ok, step } from '../lib/log.ts';
import { intFlag, parseArgs } from './lib/args.ts';
import { Scratch, ulspBin } from './lib/paths.ts';
import { QaError } from './lib/stats.ts';
import { mulberry32 } from './soak.ts';

export type Files = Record<string, string>;
/** By probe, `w7/use.py _at1_7`: `w7/pkg/a.py:3` of a definition; `lib` and `value` of none. */
export type Truth = Record<string, string[]>;
/** By probe, each definition that it has an edge to, and whether that is a certain one. */
export type Edges = Map<string, Map<string, boolean>>;

const FILES = {
  'pkg/__init__.py': 'pkg',
  'pkg/run.py': 'pkg.run',
  'pkg/a.py': 'pkg.a',
  'pkg/b.py': 'pkg.b',
  'kit/__init__.py': 'kit',
  'kit/run.py': 'kit.run',
  'use.py': 'use',
};
const MOST = 3; // statements a file

/** What no definition stands for. */
const VALUES = [
  'if FLAG:\n    run = lambda: "value"',
  'try:\n    from lib import run\nexcept ImportError:\n    run = lambda: "value"',
  'run, _rest = (lambda: "value"), 1',
  'for run in [lambda: "value"]:\n    pass',
  'def _set():\n    global run\n    run = lambda: "value"',
];

type Draw = <T>(from: readonly T[]) => T;

/** `run` is `run7` in project 7, so that no name is one of another project's too. */
class Module {
  lines: string[] = [];
  /** How the code here calls a module as a whole, once it imports one so. */
  whole = '';
  constructor(
    readonly path: string,
    readonly n: number,
    readonly draw: Draw,
  ) {}

  add(text: string) {
    this.lines.push(...text.split('\n'));
  }

  /** What a definition that starts `below` lines further down returns when it is called. */
  mark(below = 0): string {
    return `"w${this.n}/${this.path}:${this.lines.length + 1 + below}"`;
  }

  /** `run = _Stand()`, which has the function `_open` or not. */
  standIn(name: string) {
    const cls = `_Stand${this.n}x${this.lines.length}`;
    this.add(`except ImportError:\n    class ${cls}:\n        limit = 1`);
    if (this.draw([true, false]))
      this.add(`\n        def _open${this.n}(self):\n            return ${this.mark(1)}`);
    this.add(`\n    ${name} = ${cls}()`);
  }

  /** As code of this file may call `module`. */
  spelled(module: string): string {
    const [first, rest = ''] = module.split('.', 2);
    const inside = this.path.startsWith(`${first}/`) && this.draw([true, true, false]);
    return inside ? `.${rest}` : module;
  }

  defined(name: string, indent = '') {
    if (this.draw([true, true, false])) {
      this.add(`${indent}def ${name}():\n${indent}    return ${this.mark()}`);
      return;
    }
    const inner = `${indent}    `;
    this.add(
      `${indent}class ${name}:\n${inner}mark = ${this.mark()}\n\n${inner}@staticmethod\n` +
        `${inner}def _open${this.n}():\n${inner}    return ${this.mark(4)}`,
    );
  }

  /** `named`: what is imported in the place of a `*`, in a function, which may have none. */
  imported(indent = '', named = '*') {
    const { n, draw } = this;
    const own = FILES[this.path as keyof typeof FILES];
    const from = draw(
      ['pkg', 'pkg', 'pkg.run', 'pkg.a', 'pkg.b', 'kit', 'kit.run', 'lib'].filter((m) => m !== own),
    );
    const file = from.replace('run', `run${n}`);
    const taken = draw([
      ...[`run${n}`, `run${n}`, `run${n}`, `go${n}`, `go${n} as run${n}`, `run${n} as go${n}`],
      ...[`run${n}, go${n}`, '*', '*', '*'],
      ...(from === 'pkg' ? [`run${n}, a`, 'a', `a as run${n}`] : []),
    ]);
    const whole = [`import ${file}`, `import ${file} as run${n}`];
    const members = `from ${this.spelled(file)} import ${taken === '*' ? named : taken}`;
    this.add(indent + draw([...whole, members, members, members, members, members]));
  }

  statement() {
    const { n, draw } = this;
    const name = draw([`run${n}`, `run${n}`, `go${n}`]);
    const kind = draw([
      ...['def', 'def', 'def', 'import', 'import', 'import', 'import', 'import', 'import'],
      ...[
        'if def',
        'if import',
        'try',
        'try def',
        'whole',
        'whole',
        'all',
        'all',
        'more',
        'typed',
        'value',
        'plain',
        'none',
        'stand-in',
        'stand-in',
        'global',
      ],
    ]);
    if (kind === 'def') this.defined(name);
    if (kind === 'import') this.imported();
    if (kind === 'whole') {
      const module = draw(['pkg', 'pkg', 'pkg.a', 'pkg.b', `pkg.run${n}`, `pkg.run${n}`, 'kit']);
      const alias = draw([`_whole${n}`, '']);
      this.add(`import ${module}${alias && ` as ${alias}`}`);
      this.whole = alias || module;
    }
    if (kind.startsWith('if')) this.add('if FLAG:');
    if (kind === 'if def') this.defined(name, '    ');
    if (kind === 'if import') this.imported('    ');
    if (kind === 'stand-in') {
      this.add('try:');
      this.imported('    ');
      this.standIn(name);
    }
    if (kind.startsWith('try')) {
      this.add(`try:\n    from lib import ${name}\nexcept ImportError:`);
      if (kind === 'try') this.add('    pass');
      else this.defined(name, '    ');
    }
    if (kind === 'all') {
      const names = draw([[`run${n}`], [`run${n}`], [`go${n}`], ['a'], [`run${n}`, `go${n}`], []]);
      this.add(`__all__ = [${names.map((each) => `"${each}"`).join(', ')}]`);
    }
    if (kind === 'more') this.add(`__all__ = []\n__all__ += ["${name}"]`);
    if (kind === 'value') {
      this.add(draw(VALUES).replaceAll('run', name).replaceAll('value', `value of ${name}`));
    }
    if (kind === 'plain') this.add(`${name} = (lambda: ${this.mark()})`);
    if (kind === 'none') this.add(`${name} = None`);
    if (kind === 'typed') this.add(`${name}: object`);
    if (kind === 'global') {
      this.add(`def _set${this.lines.length}():\n    global ${name}`);
      this.imported('    ', name);
    }
  }

  /** Code that uses the name here: while the module is read, and in a function that runs later. */
  probed(at: string) {
    const uses = {
      [`_at${at}_${this.n}`]: `run${this.n}()`,
      [`_open${at}_${this.n}`]: `run${this.n}._open${this.n}()`,
      ...(this.whole && {
        [`_whole${at}_${this.n}`]: `${this.whole}.run${this.n}()`,
        [`_deep${at}_${this.n}`]: `${this.whole.replace(/[.]run.*/, '')}.run${this.n}._open${this.n}()`,
      }),
    };
    for (const [probe, use] of Object.entries(uses)) {
      if (at === 'Later') this.add(`\n\ndef ${probe}():\n    return ${use}`);
      else
        this.add(
          `\n\nclass ${probe}:\n    try:\n        got = ${use}\n    except Exception:\n        got = None`,
        );
    }
    this.add('\n');
  }

  text(): string {
    this.add(`def _open${this.n}():\n    return ${this.mark()}\n\n`);
    const least = this.path === 'use.py' ? 1 : 0;
    const count = this.draw([least, 1, 1, 2, 2, MOST]);
    for (let i = 0; i < count; i++) {
      if (this.path === 'use.py' && i === 0) this.imported();
      else this.statement();
      this.probed(String(i));
    }
    this.probed('Later');
    // A value is by the variable's own definition, the first of the file, where it has one.
    const text = this.lines.map((line) =>
      line.replace(/value of (\w+)/, (_, name) => {
        const own = this.lines.findIndex(
          (l) => l.startsWith(`${name}: `) || l.startsWith(`${name} = `),
        );
        return own < 0 ? 'value' : `w${this.n}/${this.path}:${own + 1}`;
      }),
    );
    return `${text.join('\n').trimEnd()}\n`;
  }
}

/** Project `n` of a seed: always the same files. */
export function worldOf(n: number, seed: number): Files {
  const rand = mulberry32(seed * 1_000_003 + n);
  const draw: Draw = (from) => from[Math.floor(rand() * from.length)] as (typeof from)[number];
  const out: Files = {};
  for (const path of Object.keys(FILES))
    out[path.replace('/run.py', `/run${n}.py`)] = new Module(path, n, draw)
      .text()
      .replaceAll('/run.py:', `/run${n}.py:`);
  return out;
}

/** Runs each project in every way, in a process of its own with nothing but the standard library. */
const RUNNER = `
import builtins, itertools, json, os, sys, types
root, count = sys.argv[1], int(sys.argv[2])
sys.pycache_prefix = os.path.join(root, os.pardir, "pyc")
sys.path[:0] = [""]
truth = {}

def told(call):
    try:
        got = call()
    except Exception:
        return None
    return got if isinstance(got, str) else getattr(got, "mark", None)

def forget():
    for name in [m for m in sys.modules if m.split(".")[0] in ("pkg", "kit", "use", "lib")]:
        del sys.modules[name]

def note(n, module, probe, got):
    if got is not None:
        path = os.path.relpath(module.__file__, root).replace(os.sep, "/")
        truth.setdefault(path + " " + probe, set()).add(got)

def world(n, first, has, flag):
    forget()
    lib = types.ModuleType("lib")
    if has:
        for name in ("run", "go"):
            made = type(name, (), {"mark": "lib", "_open%d" % n: staticmethod(lambda: "lib")})
            setattr(lib, name + str(n), made)
    sys.modules["lib"] = lib
    builtins.FLAG = flag
    try:
        __import__(first)
        __import__("use")
    except Exception:
        return
    ours = [m for name, m in list(sys.modules.items()) if name.split(".")[0] in ("pkg", "kit", "use")]
    for m in ours:
        for name, value in list(vars(m).items()):
            if hasattr(value, "got") and getattr(value, "__module__", "") == m.__name__:
                note(n, m, name, told(lambda: value.got))
    def later():
        for m in ours:
            for name, value in list(vars(m).items()):
                if name.startswith(("_atLater", "_openLater", "_wholeLater", "_deepLater")) and value.__module__ == m.__name__:
                    note(n, m, name, told(value))
    later()
    for m in ours:
        for name, value in list(vars(m).items()):
            if name.startswith("_set") and value.__module__ == m.__name__:
                told(value)
    later()

for n in range(count):
    sys.path[0] = os.path.join(root, "w%d" % n)
    # world() takes what a module raises for a way it cannot run. One that is no Python is our error.
    for folder, _, files in os.walk(sys.path[0]):
        for file in files:
            with open(os.path.join(folder, file), encoding="utf-8") as text:
                compile(text.read(), text.name, "exec")
    firsts = ["use", "pkg", "pkg.a", "pkg.b", "pkg.run%d" % n, "kit", "kit.run%d" % n]
    for first, has, flag in itertools.product(firsts, (False, True), (False, True)):
        world(n, first, has, flag)
print(json.dumps({k: sorted(v) for k, v in truth.items()}))
`;

/** The edges of an export (`ulsp export --jsonl`) from each probe to what it calls. */
export function edgesOf(jsonl: string): Edges {
  const nodes = new Map<number, { path: string; name: string; line: number }>();
  const out: Edges = new Map();
  for (const line of jsonl.split('\n')) {
    if (!line) continue;
    const row = JSON.parse(line);
    if (row.type === 'node') {
      nodes.set(row.id, row);
      continue;
    }
    const [from, to] = [nodes.get(row.from), nodes.get(row.to)];
    if (
      !from ||
      !to ||
      !row.kind.startsWith('calls') ||
      !/^_(at|open|whole|deep)\w+_\d+$/.test(from.name)
    )
      continue;
    const probe = `${from.path} ${from.name}`;
    const known = out.get(probe) ?? new Map<string, boolean>();
    const target = `${to.path}:${to.line}`;
    known.set(target, known.get(target) || row.certain);
    out.set(probe, known);
  }
  return out;
}

export interface Verdict {
  probes: number;
  /** Certain, and some run reached another. */
  wrong: string[];
  /** No edge, and some run reached one of the project's. */
  none: string[];
  /** The same of a member in a file that declares the name an `object`, which has none. */
  declared: string[];
  /** One that a run reached is not among those that are listed. */
  unlisted: string[];
  /** Every run reached the one, and it is listed as a guess. */
  unproven: string[];
}

/** The files that say `run7: object`. ulsp believes them, as a type checker does, whatever value the
 *  name is given (docs/analysis/known-limits.md). */
export function declaring(files: Files): string[] {
  return Object.keys(files).filter((path) => /^run\d+: object$/m.test(files[path] ?? ''));
}

/** `believed`: those of declaring(). */
export function judged(truth: Truth, edges: Edges, believed: ReadonlySet<string>): Verdict {
  const out: Verdict = { probes: 0, wrong: [], none: [], declared: [], unlisted: [], unproven: [] };
  for (const [probe, reached] of Object.entries(truth)) {
    out.probes++;
    const said = edges.get(probe) ?? new Map<string, boolean>();
    const ours = reached.filter((r) => r.includes(':'));
    const sure = [...said].filter(([, certain]) => certain).map(([target]) => target);
    const what = `${probe}: Python ${reached.join(', ')}; ulsp ${
      [...said].map(([target, certain]) => target + (certain ? '!' : '?')).join(', ') || 'nothing'
    }`;
    if (sure.some((target) => reached.some((r) => r !== target))) out.wrong.push(what);
    else if (ours.length && !said.size) {
      const [path = '', name] = probe.split(' ');
      const member = name?.startsWith('_open') && believed.has(path);
      (member ? out.declared : out.none).push(what);
    } else if (ours.some((r) => !said.has(r))) out.unlisted.push(what);
    else if (reached.length === 1 && ours.length === 1 && !sure.length) out.unproven.push(what);
  }
  return out;
}

export async function pythonNamesMain(args: string[]): Promise<number> {
  const p = parseArgs(args, ['--seed', '--show']);
  const worlds = intFlag({ ...p, values: { worlds: p.positional[0] ?? '2000' } }, 'worlds', 2000);
  const seed = intFlag(p, '--seed', 1);
  const show = intFlag(p, '--show', 5);
  const bin = ulspBin();
  using scratch = new Scratch('python-names');
  const root = join(scratch.dir, 'worlds');
  step(`drawing ${worlds} projects from seed ${seed}`);
  const believed = new Set<string>();
  for (let n = 0; n < worlds; n++) {
    const files = worldOf(n, seed);
    for (const path of declaring(files)) believed.add(`w${n}/${path}`);
    for (const [path, text] of Object.entries(files)) {
      const file = join(root, `w${n}`, path);
      mkdirSync(dirname(file), { recursive: true });
      writeFileSync(file, text);
    }
  }

  const must = async (what: string, argv: string[], env = {}) => {
    const done = await run(argv, scratch.dir, { ...process.env, ...env });
    if (done.code !== 0)
      throw new QaError(`${what} exited ${done.code}: ${done.stderr.slice(-400)}`);
    return done.stdout;
  };
  step('Python runs each of them');
  const runner = join(scratch.dir, 'runner.py');
  writeFileSync(runner, RUNNER);
  const truth: Truth = JSON.parse(
    await must('python3', ['python3', '-I', runner, root, String(worlds)]),
  );
  step(`${bin} indexes them`);
  const env = { XDG_CACHE_HOME: scratch.cacheHome, ULSP_NO_UPDATE_CHECK: '1' };
  await must('ulsp init', [bin, 'init', '--no-marker', root], env);
  const edges = edgesOf(
    await must('ulsp export', [bin, 'export', '-', '--jsonl', '--root', root], env),
  );

  const verdict = judged(truth, edges, believed);
  const failures = { 'certain and wrong': verdict.wrong, 'nothing at all': verdict.none };
  const notes = {
    'nothing of what is declared an object': verdict.declared,
    'not among those listed': verdict.unlisted,
    'one, and a guess': verdict.unproven,
  };
  for (const [what, rows] of Object.entries({ ...failures, ...notes })) {
    step(`${what}: ${rows.length} of ${verdict.probes} uses`);
    for (const row of rows.slice(0, show)) console.log(`  ${row}`);
  }
  if (Object.values(failures).every((rows) => rows.length === 0)) {
    ok(`python-names: ${verdict.probes} uses in ${worlds} projects`);
    return 0;
  }
  const [first] = [...verdict.wrong, ...verdict.none];
  const n = Number(/^w(\d+)\//.exec(first ?? '')?.[1]);
  for (const [path, text] of Object.entries(worldOf(n, seed)))
    console.log(`--- w${n}/${path}\n${text}`);
  fail(`python-names: see project ${n} of seed ${seed} above`);
  return 1;
}
