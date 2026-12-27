import { describe, expect, it } from 'bun:test';

import { run } from './cmd.ts';
import { trackedFiles } from './git.ts';
import { type Blob, SecretScanError, secretName, secretsAmong } from './looks-secret.ts';
import { scratchDir } from './scratch.ts';

// In halves, so that this file is none.
const TOKENS = {
  key: ['-----BEGIN OPENSSH', 'PRIVATE KEY-----'].join(' '),
  pkcs8: ['-----BEGIN', 'PRIVATE KEY-----'].join(' '),
  github: ['ghp', 'a1B2'.repeat(9)].join('_'),
  npm: ['//registry.npmjs.org/:_authToken=npm', 'a1B2'.repeat(9)].join('_'),
  aws: ['AKIA', 'ABCD'.repeat(4)].join(''),
  anthropic: ['sk', 'ant', 'api03-abcdefghijklmnopqrst'].join('-'),
};

describe('what looks like a secret', () => {
  it('is a file by one of these names, in any directory', () => {
    for (const path of [
      '.env',
      'a/.env.local',
      'deploy/prod.env',
      'credentials',
      'x/Secrets.yml',
      '.npmrc',
      'home/id_ed25519',
      'tls/server.key',
      'tls/server.PEM',
    ])
      expect({ path, secret: secretName(path) }).toEqual({ path, secret: true });
  });

  it('is no file of this repository, so that an edit of one stops nobody', async () => {
    const files = await trackedFiles([]);
    expect(files).toContain('.env.example');
    expect(files.filter(secretName)).toEqual([]);
  });

  it('is a text with a key or a token in it, whatever the file is called', async () => {
    using scratch = scratchDir('ulsp-secret-');
    const { dir } = scratch;
    await run(['git', 'init', '-q'], dir);
    const blob = async (path: string, text: string): Promise<Blob> => {
      const { stdout } = await run(['git', 'hash-object', '-w', '--stdin'], dir, undefined, text);
      return { oid: stdout.trim(), path };
    };
    const clean = await Promise.all([
      blob('a.md', 'a -----BEGIN CERTIFICATE----- and a PRIVATE KEY, ghp_short, task-ant-hill'),
      blob('empty', ''),
    ]);
    expect(await secretsAmong(dir, clean)).toEqual([]);
    expect(await secretsAmong(dir, [])).toEqual([]);
    for (const [name, token] of Object.entries(TOKENS)) {
      const dirty = await blob(`${name}.json`, `{"mine": "${token}"}\n`);
      expect(await secretsAmong(dir, [...clean, dirty])).toEqual([`${name}.json`]);
    }
    // Past the first command line, and in a file git calls binary.
    const many = Array.from({ length: 501 }, () => clean[0] as Blob);
    const binary = await blob('z.bin', `\0${TOKENS.github}`);
    expect(await secretsAmong(dir, [...many, binary])).toEqual(['z.bin']);
    const gone = { oid: 'f'.repeat(40), path: 'x' };
    await expect(secretsAmong(dir, [gone])).rejects.toThrow(SecretScanError);
  });
});
