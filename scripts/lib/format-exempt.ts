/** Directories whose own `.clang-format` turns formatting off, so no run over them can find anything. */
import { existsSync, readFileSync } from 'node:fs';
import { dirname } from 'node:path';

/**
 * The exempt directories above `files` (repo-relative), each with a trailing
 * slash. clang-format reads the nearest `.clang-format` going up, so that one
 * decides, and only a plain top-level `DisableFormat: true` counts: one scoped to
 * a language section, or inheriting, is left for clang-format to judge.
 */
export function exemptDirs(root: string, files: string[]): string[] {
  const verdicts = new Map<string, boolean>();
  const exempt = (dir: string): boolean => {
    const known = verdicts.get(dir);
    if (known !== undefined) return known;
    const config = `${root}/${dir}/.clang-format`;
    let verdict = false;
    if (existsSync(config)) {
      const text = readFileSync(config, 'utf8');
      verdict =
        /^DisableFormat:\s*true\s*$/m.test(text) && !/^(?:---|Language:|BasedOnStyle:)/m.test(text);
    } else if (dir !== '.') verdict = exempt(dirname(dir));
    verdicts.set(dir, verdict);
    return verdict;
  };
  return [...new Set(files.map((file) => dirname(file)))].filter(exempt).map((dir) => `${dir}/`);
}
