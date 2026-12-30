import { describe, expect, it } from 'bun:test';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { scratchDir } from '../../lib/scratch.ts';
import { plainGit, trackAll } from './checkout.ts';

describe('plainGit', () => {
  // vscode keeps databases in git LFS: with git-lfs on the machine its checkout went to fetch
  // them, failed, and ended a run over 22 projects in the eleventh.
  it('checks a project out as it is stored, whatever the settings of this machine do', async () => {
    using scratch = scratchDir('qa-plain-git-');
    const [from, to] = [join(scratch.dir, 'from'), join(scratch.dir, 'to')];
    mkdirSync(from);
    writeFileSync(join(from, '.gitattributes'), '*.db filter=lfs\n');
    writeFileSync(join(from, 'base.db'), 'version https://git-lfs.github.com/spec/v1\n');
    writeFileSync(join(from, 'a.ts'), 'one();\ntwo();\n');
    await trackAll(from);
    const who = ['-c', 'user.name=t', '-c', 'user.email=t@example.com'];
    await plainGit(['-C', from, ...who, 'commit', '-q', '-m', 'one']);

    const settings = join(scratch.dir, 'gitconfig');
    writeFileSync(
      settings,
      '[filter "lfs"]\n\tsmudge = false\n\trequired = true\n[core]\n\tautocrlf = true\n',
    );
    const env = { ...process.env, GIT_CONFIG_GLOBAL: settings };
    await plainGit(['clone', '-q', from, to], env);
    expect(readFileSync(join(to, 'base.db'), 'utf8')).toStartWith('version https://git-lfs');
    expect(readFileSync(join(to, 'a.ts'), 'utf8')).toBe('one();\ntwo();\n');
  });

  it('says which command failed, and how', async () => {
    using scratch = scratchDir('qa-plain-git-');
    await expect(plainGit(['-C', scratch.dir, 'rev-parse', 'HEAD'])).rejects.toThrow(
      /`git -C .* rev-parse HEAD`: fatal: not a git repository/,
    );
  });
});
