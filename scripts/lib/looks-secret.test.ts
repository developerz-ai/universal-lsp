import { describe, expect, it } from 'bun:test';

import { run } from './cmd.ts';
import { trackedFiles } from './git.ts';
import { SecretScanError, secretName, secretsIn } from './looks-secret.ts';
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

  /** A repository, and what commits these files in it with that message. */
  const repository = async (dir: string) => {
    const git = async (...args: string[]) => {
      const own = ['-c', 'user.name=t', '-c', 'user.email=t@t'];
      const { code, stdout, stderr } = await run(['git', ...own, ...args], dir);
      if (code !== 0) throw new Error(`git ${args.join(' ')}: ${stderr}`);
      return stdout.trim();
    };
    await git('init', '-q', '-b', 'main');
    const commit = async (files: Record<string, string>, message = 'x') => {
      for (const [path, text] of Object.entries(files)) await Bun.write(`${dir}/${path}`, text);
      await git('add', '-A', '-f');
      await git('commit', '-q', '--allow-empty', '-m', message);
    };
    return { git, commit };
  };

  it('is read in what is pushed, not in what `git replace` shows here in its place', async () => {
    using scratch = scratchDir('ulsp-secret-');
    const { git, commit } = await repository(scratch.dir);
    await commit({ a: 'clean' });
    await commit({ b: 'clean' });
    const clean = await git('rev-parse', 'HEAD');
    await git('reset', '-q', '--hard', 'HEAD^');
    await commit({ b: TOKENS.github }, TOKENS.aws);
    const secret = await git('rev-parse', 'HEAD');
    await git('replace', secret, clean);
    expect(await git('show', `${secret}:b`)).toBe('clean');
    const short = await git('rev-parse', '--short', secret);
    const found = await secretsIn(scratch.dir, ['HEAD', '--not', 'HEAD^']);
    expect(found).toEqual(['b', `the message of ${short}`]);
  });

  it('is a text with a key or a token in it, whatever the file is called', async () => {
    using scratch = scratchDir('ulsp-secret-');
    const { dir } = scratch;
    const { commit } = await repository(dir);
    const clean = 'a -----BEGIN CERTIFICATE----- and a PRIVATE KEY, ghp_short, task-ant-hill';
    // More than one command line takes, the first commit of all, and a path git would quote.
    const many = Array.from({ length: 501 }, (_, i) => [`many/${i}`, `${i}`] as const);
    await commit({ 'ä "b".md': clean, empty: '', ...Object.fromEntries(many) }, clean);
    expect(await secretsIn(dir, ['HEAD'])).toEqual([]);
    expect(await secretsIn(dir, ['HEAD', '--not', 'HEAD'])).toEqual([]);
    for (const [name, token] of Object.entries(TOKENS)) {
      await commit({ [`${name} ü.json`]: `{"mine": "${token}"}\n` });
      expect(await secretsIn(dir, ['HEAD', '--not', 'HEAD^'])).toEqual([`${name} ü.json`]);
    }
    // In a file git calls binary.
    await commit({ 'z.bin': `\0${TOKENS.github}` });
    expect(await secretsIn(dir, ['HEAD', '--not', 'HEAD^'])).toEqual(['z.bin']);
    expect(await secretsIn(dir, ['HEAD'])).toHaveLength(Object.keys(TOKENS).length + 1);
    await expect(secretsIn(dir, ['f'.repeat(40)])).rejects.toThrow(SecretScanError);
  });

  it('is looked for in each commit whole: its message, each path, and what a merge adds', async () => {
    using scratch = scratchDir('ulsp-secret-');
    const { git, commit } = await repository(scratch.dir);
    const since = async () => await secretsIn(scratch.dir, ['HEAD', '--not', 'base']);
    await commit({ a: 'A=1' });
    await git('branch', 'base');
    await commit({}, `try\n\nwith ${TOKENS.npm}`);
    const said = `the message of ${await git('rev-parse', '--short', 'HEAD')}`;
    expect(await since()).toEqual([said]);
    // The text of a file that is there, and gone again since.
    await commit({ '.env': 'A=1' });
    await git('rm', '-q', '.env');
    await commit({});
    expect(await since()).toEqual(['.env', said]);
    // By neither side, only by who merged them.
    await git('switch', '-q', '-c', 'side', 'base');
    await commit({ b: '' });
    await git('switch', '-q', '-c', 'other', 'base');
    await commit({ c: '' });
    await git('merge', '-q', '--no-ff', '--no-commit', 'side');
    await commit({ 'x.key': '' });
    expect(await since()).toEqual(['x.key']);
  });
});
