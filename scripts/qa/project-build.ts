/**
 * Which SCIP commands only READ the project they index. Any other may run the project's own
 * code (a build script, a procedural macro, a setup.py, a Gradle or npm hook), so its manifest
 * row must say `runsProjectBuild`, and scip.ts then refuses it without --allow-project-build.
 * An unknown command is refused, not trusted: add it here after reading what it runs.
 */
interface Reader {
  /** The arguments it must start with. */
  starts?: string[];
  /** Words of the command or of its `env` prefix without which it would do more than read. */
  needs?: string[];
}

const READERS: Record<string, Reader> = {
  // Starts `python -c` and pip for their search paths; without this, Python would import a
  // module of the project that has a standard one's name.
  '{tools}/scip-python': { needs: ['PYTHONSAFEPATH=1'] },
  '{tools}/scip-typescript': {},
  '{tools}/scip-ruby': {},
  '{tools}/scip-clang': {},
  // Starts `go list`: no toolchain or module the project names is fetched, and no cgo.
  '{tools}/scip-go': { needs: ['CGO_ENABLED=0', 'GOPROXY=off', 'GOTOOLCHAIN=local'] },
  // No annotation processor: those are the project's and its dependencies' code.
  javac: { needs: ['-proc:none'] },
  java: { starts: ['-jar', '{tools}/scip-java', 'aggregate'] },
  // scip-java's own plugin, out of the pinned download.
  sh: { starts: ['-c', 'unzip -q "$1" scip-plugin.jar -d "$2" || [ $? -eq 1 ]'] },
};

/** The program of the first command that may run the project's code; undefined when all only read. */
export function mayBuildProject(commands: readonly string[][]): string | undefined {
  for (const command of commands) {
    const words = command[0] === 'env' ? command.slice(1) : command;
    const at = words.findIndex((word) => command[0] !== 'env' || !/^\w+=/.test(word));
    const program = words[at] ?? 'env';
    const args = words.slice(at + 1);
    const reader = Object.hasOwn(READERS, program) ? READERS[program] : undefined;
    const reads =
      reader !== undefined &&
      (reader.starts ?? []).every((word, i) => args[i] === word) &&
      (reader.needs ?? []).every((word) => words.includes(word));
    if (!reads) return program;
  }
  return undefined;
}
