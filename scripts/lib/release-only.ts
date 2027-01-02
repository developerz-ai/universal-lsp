/**
 * Is a change nothing but the version bump release-please writes? Its PR builds what its base
 * already built, so CI runs the guards on it and no build lane, and release.yml then builds
 * and runs the tagged tree on every platform.
 *
 * READ FROM THE CONTENT, never from the branch, the author or the title: anybody can name a
 * branch. Every changed file is one release-please-config.json bumps, and in each the two
 * sides are equal once the product's own version, on the lines release-please marks, is
 * taken out. Anything else, an unreadable side or an unknown base included, is an ordinary
 * change and runs everything it reaches.
 */
import { changesOf } from './changelog.ts';
import { run } from './cmd.ts';
import { filesAt, REPO_ROOT } from './git.ts';

const CONFIG = 'release-please-config.json';
const MANIFEST = '.release-please-manifest.json';

/** A file's text on one side of the change; undefined when it is not there. */
export type VersionedTree = (path: string) => string | undefined;

const VERSION = /^\d+\.\d+\.\d+$/;

/** `text` with `version` taken out of the places release-please rewrites. */
function withoutVersion(text: string, version: string): string {
  const [major, minor, patch] = version.split('.') as [string, string, string];
  const parts: Record<string, string> = { version, major, minor, patch };
  const whole = (value: string) =>
    new RegExp(`(?<![\\w.])${value.replaceAll('.', '\\.')}(?![\\w.])`);
  let block: string | undefined;
  return text
    .split('\n')
    .map((line) => {
      const marker = /x-release-please-(start-)?(version|major|minor|patch|end)\b/.exec(line);
      if (marker?.[2] === 'end') block = undefined;
      else if (marker?.[1]) block = marker[2];
      else {
        const part = marker?.[2] ?? block;
        if (part !== undefined) return line.replace(whole(parts[part] as string), `<${part}>`);
      }
      return line;
    })
    .join('\n');
}

/** The manifest's versions, or undefined when it holds anything else. */
function versionsOf(text: string | undefined): Record<string, string> | undefined {
  let json: unknown;
  try {
    json = JSON.parse(text ?? '');
  } catch {
    return undefined;
  }
  if (typeof json !== 'object' || json === null || Array.isArray(json)) return undefined;
  const entries = Object.entries(json);
  return entries.every(([, v]) => typeof v === 'string' && VERSION.test(v))
    ? (Object.fromEntries(entries) as Record<string, string>)
    : undefined;
}

/** Why `changed` is more than a version bump; undefined when it is exactly that. */
export function notReleaseOnly(
  changed: readonly string[],
  before: VersionedTree,
  after: VersionedTree,
): string | undefined {
  if (changed.length === 0) return 'no change to read';
  if (!changed.includes(MANIFEST)) return `the manifest ${MANIFEST} is unchanged`;
  const from = versionsOf(before(MANIFEST));
  const to = versionsOf(after(MANIFEST));
  if (from === undefined || to === undefined) return `the manifest ${MANIFEST} is not versions`;
  if (Object.keys(from).join() !== Object.keys(to).join())
    return `the manifest ${MANIFEST} lists other products`;

  const { packages = {} } = JSON.parse(after(CONFIG) ?? '{}') as {
    packages?: Record<string, { 'extra-files'?: string[] }>;
  };
  const prose = new Set([changesOf(to['.'] ?? '')]);
  const productOf = new Map<string, string>();
  for (const [dir, { 'extra-files': files = [] }] of Object.entries(packages)) {
    const prefix = dir === '.' ? '' : `${dir}/`;
    prose.add(`${prefix}CHANGELOG.md`);
    for (const file of files) productOf.set(`${prefix}${file}`, dir);
  }
  for (const path of changed) {
    if (path === MANIFEST || prose.has(path)) continue;
    const product = productOf.get(path);
    if (product === undefined) return `${path} is no file a release bumps`;
    const [was, is] = [before(path), after(path)];
    const [old, next] = [from[product], to[product]];
    if (was === undefined || is === undefined || old === undefined || next === undefined)
      return `${path} is on one side only`;
    if (withoutVersion(was, old) !== withoutVersion(is, next))
      return `${path} changes more than its version`;
  }
  return undefined;
}

/** The same question about two commits: what `head` adds to its merge base with `baseRef`. */
export async function releaseOnly(
  baseRef: string,
  head = 'HEAD',
  root = REPO_ROOT,
): Promise<boolean> {
  const fork = await run(['git', 'merge-base', baseRef, head], root);
  if (fork.code !== 0) return false;
  const base = fork.stdout.trim();
  const raw = await run(['git', 'diff', '-z', '--raw', '--no-renames', base, head], root);
  if (raw.code !== 0) return false;
  // `:100644 100644 <sha> <sha> M`, the path: content alone, of regular files. Not a mode, a link,
  // or an add but of the changelog of a version.
  const fields = raw.stdout.split('\0').filter(Boolean);
  const changed = fields.filter((_, i) => i % 2 === 1);
  const plain = (how: string, path: string) =>
    /^:100644 100644 [0-9a-f]+ [0-9a-f]+ M$/.test(how) ||
    (/^:000000 100644 0+ [0-9a-f]+ A$/.test(how) && path.startsWith(changesOf('').slice(0, -3)));
  if (!changed.every((path, i) => plain(fields[2 * i] as string, path))) return false;

  const read = (ref: string) => filesAt(ref, [...changed, CONFIG], root);
  return notReleaseOnly(changed, await read(base), await read(head)) === undefined;
}
