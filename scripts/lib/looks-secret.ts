/**
 * What looks like a secret, by its name or its text, before `bin/dev remote` makes it public. A
 * net and no proof: a password in a comment has neither. It names the file, never what is in it.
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

export interface Blob {
  oid: string;
  path: string;
}

export class SecretScanError extends Error {}

/** The paths of `blobs`, objects of the repository at `root`, that look like a secret. */
export async function secretsAmong(root: string, blobs: readonly Blob[]): Promise<string[]> {
  const patterns = TEXTS.flatMap((text) => ['-e', text]);
  const hits = new Set<string>();
  for (let i = 0; i < blobs.length; i += AT_ONCE) {
    const oids = blobs.slice(i, i + AT_ONCE).map(({ oid }) => oid);
    const found = await run(['git', 'grep', '-z', '-l', '-a', '-E', ...patterns, ...oids], root);
    // 1 is "none". Anything else has looked at nothing, which is no pass.
    if (found.code > 1) throw new SecretScanError(`git grep: ${found.stderr.trim()}`);
    for (const oid of found.stdout.split('\0')) hits.add(oid);
  }
  const secret = blobs.filter(({ oid, path }) => hits.has(oid) || secretName(path));
  return [...new Set(secret.map(({ path }) => path))].sort();
}
