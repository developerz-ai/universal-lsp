/**
 * Which SCIP commands only READ the project they index. Any other may run the project's own
 * code (a build script, a procedural macro, a setup.py, a Gradle or npm hook), so its manifest
 * row must say `runsProjectBuild`, and scip.ts then refuses it without --allow-project-build.
 * An unknown command is refused, not trusted: add it here after reading what it runs.
 */
interface Reader {
  /** The arguments it must start with. */
  starts?: string[];
  /**
   * Variables its `env` prefix must assign, each exactly once and to this value. Twice is
   * refused even when one is safe: the effective value is the last, and nobody should have to
   * work out which that is.
   */
  env?: Record<string, string>;
  /**
   * Options it must pass, each exactly once, and the prefixes of every option that would
   * override or undo them: any argument starting with one, but the required option itself,
   * is refused.
   */
  options?: { once: string[]; overriddenBy: string[] };
}

const READERS: Record<string, Reader> = {
  // Starts `python -c` and pip for their search paths; without this, Python would import a
  // module of the project that has a standard one's name.
  '{tools}/scip-python': { env: { PYTHONSAFEPATH: '1' } },
  '{tools}/scip-typescript': {},
  '{tools}/scip-ruby': {},
  '{tools}/scip-clang': {},
  // Starts `go list`: no toolchain or module the project names is fetched, and no cgo.
  '{tools}/scip-go': { env: { CGO_ENABLED: '0', GOPROXY: 'off', GOTOOLCHAIN: 'local' } },
  // No annotation processor: those are the project's and its dependencies' code. javac keeps
  // the last -proc:, runs any -processor it is named, and -J hands the JVM an agent.
  javac: {
    options: {
      once: ['-proc:none'],
      overriddenBy: [
        '-proc:',
        '-processor',
        '--processor-path',
        '--processor-module-path',
        '-J-javaagent',
        '-J-agentlib',
        '-J-agentpath',
      ],
    },
  },
  java: { starts: ['-jar', '{tools}/scip-java', 'aggregate'] },
  // scip-java's own plugin, out of the pinned download.
  sh: { starts: ['-c', 'unzip -q "$1" scip-plugin.jar -d "$2" || [ $? -eq 1 ]'] },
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

/** Does `command`, as parsed, do what `reader` needs for it only to read? */
function onlyReads(reader: Reader, { assignments, args }: ReturnType<typeof parse>): boolean {
  const starts = (reader.starts ?? []).every((word, i) => args[i] === word);
  const env = Object.entries(reader.env ?? {}).every(([name, value]) => {
    const values = assignments.filter((m) => m[1] === name).map((m) => m[2]);
    return values.length === 1 && values[0] === value;
  });
  const { once = [], overriddenBy = [] } = reader.options ?? {};
  const options =
    once.every((option) => args.filter((arg) => arg === option).length === 1) &&
    args.every(
      (arg) => once.includes(arg) || !overriddenBy.some((prefix) => arg.startsWith(prefix)),
    );
  return starts && env && options;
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
