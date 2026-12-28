/**
 * What looks like a secret, by its name or its text, before `bin/dev remote` makes it public. A
 * net and no proof: a password in a comment has neither. It names the file or the commit, never
 * what is in it.
 */
import { run } from './cmd.ts';

const NAMES = [
  /^\.env(?:\..+)?$|\.env$/,
  /^(?:credentials|secrets?)(?:\.(?:json|ya?ml|toml|ini|env|txt|properties))?$/,
  /^\.(?:npmrc|netrc|pypirc|pgpass|htpasswd|git-credentials)$/,
  /^id_(?:rsa|dsa|ecdsa|ed25519)$/,
  /\.(?:pem|key|p12|pfx|ppk|jks|keystore|kdbx)$/,
];
/** What a repository shows of such a file on purpose. */
const SHOWN = /^\.env\.(?:example|sample|template)$/;

export const secretName = (path: string) => {
  const name = path.slice(path.lastIndexOf('/') + 1).toLowerCase();
  return !SHOWN.test(name) && NAMES.some((pattern) => pattern.test(name));
};

/** As `git grep -E` reads them: a private key, and the tokens whose first letters say whose they are. */
const TEXTS = [
  '-----BEGIN ([A-Z]+ )*PRIVATE KEY',
  '(gh[oprsu]_|npm_)[A-Za-z0-9]{36}',
  'github_pat_[A-Za-z0-9_]{36}',
  'glpat-[A-Za-z0-9_-]{20}',
  'xox[abprs]-[A-Za-z0-9-]{20}',
  'sk-(ant|proj)-[A-Za-z0-9_-]{20}',
  '(AKIA|ASIA)[0-9A-Z]{16}',
  'AIza[0-9A-Za-z_-]{35}',
];
/** Windows takes 32,767 characters of command line. */
const AT_ONCE = 500;

export class SecretScanError extends Error {}

/**
 * What looks like a secret in the commits that `range` names, as `git rev-list` reads it. Each is
 * read whole: its message, and every path it writes, whether or not an older commit has the same
 * text under another name. Of a merge, the paths that none of its parents has so.
 */
export async function secretsIn(root: string, range: readonly string[]): Promise<string[]> {
  const git = async (argv: string[], stdin?: string) => {
    // As they are pushed: `git replace` shows another object here in the place of one.
    const res = await run(['git', '--no-replace-objects', ...argv], root, undefined, stdin);
    // 1 is grep's "none". Anything else has looked at nothing, which is no pass.
    if (res.code > (argv[0] === 'grep' ? 1 : 0))
      throw new SecretScanError(`git ${argv[0]}: ${res.stderr.trim()}`);
    return res.stdout;
  };
  const texts = TEXTS.map((text) => `--grep=${text}`);
  const said = await git(['rev-list', '--abbrev-commit', '-E', ...texts, ...range]);
  const secrets = new Set(
    said
      .split('\n')
      .filter(Boolean)
      .map((commit) => `the message of ${commit}`),
  );

  const how = ['-r', '-c', '--root', '--no-renames', '--no-commit-id', '--diff-filter=d', '-z'];
  const written = await git(['diff-tree', '--stdin', ...how], await git(['rev-list', ...range]));
  // `:<modes> <objects> <status>`, the last object the one the commit has.
  const files = [...written.matchAll(/:[^\0]* ([0-9a-f]+) [A-Z]+\0([^\0]+)\0/g)].map(
    ([, oid = '', path = '']) => ({ oid, path }),
  );
  const oids = [...new Set(files.map(({ oid }) => oid))];
  const patterns = TEXTS.flatMap((text) => ['-e', text]);
  const hits = new Set<string>();
  for (let i = 0; i < oids.length; i += AT_ONCE) {
    const some = oids.slice(i, i + AT_ONCE);
    for (const oid of (await git(['grep', '-z', '-l', '-a', '-E', ...patterns, ...some])).split(
      '\0',
    ))
      hits.add(oid);
  }
  for (const { oid, path } of files) if (hits.has(oid) || secretName(path)) secrets.add(path);
  return [...secrets].sort();
}
