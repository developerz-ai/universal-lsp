/**
 * Which SCIP commands only READ the project they index. Any other may run the project's own
 * code (a build script, a procedural macro, a setup.py, a Gradle or npm hook), so its manifest
 * row must say `runsProjectBuild`, and scip.ts then refuses it without --allow-project-build.
 * An unknown command is refused, not trusted: add it here after reading what it runs.
 */
/**
 * What a reader may be given, as an allowlist: nothing outside it passes. Its `env` prefix
 * assigns exactly these variables, each once, to these values, and no other: LD_PRELOAD,
 * PYTHONPATH or NODE_OPTIONS run code. Its arguments are `starts`, then options it is known to
 * take, each at most once, then the words `words` allows. An argument file (`@file`) is
 * arguments nobody read: only `@{sources}`, the list bin/qa writes, is allowed, where named.
 */
interface Reader {
  /** The exact words it must start with. */
  starts?: string[];
  env?: Record<string, string>;
  /** Options it may take: `true` for a bare flag, else the pattern of the value after it. */
  options?: Record<string, true | RegExp>;
  /** Options it must pass, exactly once. */
  required?: string[];
  /** Words that may be given only with these options: what makes the word safe. */
  needs?: Record<string, string[]>;
  /** Exact words it may be given anywhere after `starts`. */
  words?: string[];
}

/** A name or version a reader is told: no option, no argument file, no path. */
const LABEL = /^[\w][\w.+@-]*$/;
/** A directory of the project, relative: no option, no argument file, no way out. */
const PROJECT_DIR = /^(?!.*(?:^|\/)\.\.(?:\/|$))[\w][\w./-]*$/;
const OUT = /^\{out\}$/;
const SCIP_PLUGIN = '-Xplugin:scip -sourceroot:{root} -targetroot:{scratch}/targetroot';

const READERS: Record<string, Reader> = {
  // Starts `python -c` and pip for their search paths; without this, Python would import a
  // module of the project that has a standard one's name.
  '{tools}/scip-python': {
    env: { PYTHONSAFEPATH: '1' },
    starts: ['index'],
    options: {
      '--project-name': LABEL,
      '--project-version': LABEL,
      '--target-only': PROJECT_DIR,
      '--output': OUT,
    },
  },
  '{tools}/scip-typescript': {
    starts: ['index'],
    options: { '--no-global-caches': true, '--output': OUT },
  },
  '{tools}/scip-ruby': {
    options: { '--index-file': OUT, '--gem-metadata': LABEL },
    words: ['lib'],
  },
  '{tools}/scip-clang': { words: ['--compdb-path={compdb}', '--index-output-path={out}'] },
  // Starts `go list`: no toolchain or module the project names is fetched, and no cgo.
  '{tools}/scip-go': {
    env: { GOTOOLCHAIN: 'local', GOPROXY: 'off', GOFLAGS: '-mod=mod', CGO_ENABLED: '0' },
    options: { '--module-version': LABEL, '--output': OUT },
  },
  // No annotation processor: those are the project's and its dependencies' code. Only
  // scip-java's own plugin, from the pinned download, is loaded: without -classpath javac
  // would look for a plugin named scip on the default classpath, the project's directory.
  javac: {
    options: {
      '-proc:none': true,
      '-nowarn': true,
      '-d': /^\{scratch\}\/classes$/,
      '-classpath': /^\{scratch\}\/scip-plugin\.jar$/,
    },
    required: ['-proc:none'],
    needs: { [SCIP_PLUGIN]: ['-classpath'] },
    words: [
      '-J--add-exports=jdk.compiler/com.sun.tools.javac.api=ALL-UNNAMED',
      SCIP_PLUGIN,
      '@{sources}',
    ],
  },
  java: {
    starts: ['-jar', '{tools}/scip-java', 'aggregate'],
    options: { '--output': OUT },
    words: ['{scratch}/targetroot'],
  },
  // scip-java's own plugin, out of the pinned download.
  sh: {
    starts: [
      '-c',
      'unzip -q "$1" scip-plugin.jar -d "$2" || [ $? -eq 1 ]',
      'scip-java-unpack',
      '{tools}/scip-java',
      '{scratch}',
    ],
  },
};

const ASSIGNMENT = /^(\w+)=(.*)$/s;

/** The `env` prefix's assignments, the program and its arguments. */
function parse(command: readonly string[]) {
  const words = command[0] === 'env' ? command.slice(1) : command;
  const at = command[0] === 'env' ? words.findIndex((word) => !ASSIGNMENT.test(word)) : 0;
  const assignments = (at === -1 ? words : words.slice(0, at)).map(
    (word) => ASSIGNMENT.exec(word) as RegExpExecArray,
  );
  return { assignments, program: words[at] ?? 'env', args: at === -1 ? [] : words.slice(at + 1) };
}

/** Is `command`, as parsed, inside everything `reader` allows? */
function onlyReads(reader: Reader, { assignments, args }: ReturnType<typeof parse>): boolean {
  const env = reader.env ?? {};
  const names = assignments.map((m) => m[1] as string);
  if (names.length !== Object.keys(env).length || new Set(names).size !== names.length)
    return false;
  if (!assignments.every((m) => env[m[1] as string] === m[2])) return false;

  const starts = reader.starts ?? [];
  if (!starts.every((word, i) => args[i] === word)) return false;
  const seen = new Set<string>();
  for (let i = starts.length; i < args.length; i++) {
    const arg = args[i] as string;
    const option = Object.hasOwn(reader.options ?? {}, arg) ? reader.options?.[arg] : undefined;
    if (seen.has(arg)) return false;
    seen.add(arg);
    if (option === true) continue;
    if (option instanceof RegExp) {
      if (!option.test(args[++i] ?? '')) return false;
      continue;
    }
    if (!(reader.words ?? []).includes(arg)) return false;
  }
  const needed = Object.entries(reader.needs ?? {}).flatMap(([word, options]) =>
    seen.has(word) ? options : [],
  );
  return [...(reader.required ?? []), ...needed].every((option) => seen.has(option));
}

/** The program of the first command that may run the project's code; undefined when all only read. */
export function mayBuildProject(commands: readonly string[][]): string | undefined {
  for (const command of commands) {
    const parsed = parse(command);
    const reader = Object.hasOwn(READERS, parsed.program) ? READERS[parsed.program] : undefined;
    if (reader === undefined || !onlyReads(reader, parsed)) return parsed.program;
  }
  return undefined;
}
