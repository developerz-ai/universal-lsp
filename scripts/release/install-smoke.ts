#!/usr/bin/env bun
/**
 * Installs a release's files as its users will, before anything is signed or public:
 *
 *   bun run scripts/release/install-smoke.ts <dist>
 *
 * `<dist>` holds the files of the machine this runs on, named as release-build.yml names them.
 * The install script of that system takes them from a local server; what it installed then
 * replaces itself with a published release (`ulsp update`), since a release whose own updater is
 * broken can be repaired by hand only. On Linux the `.deb` and the `.rpm` are installed in the
 * oldest Debian and RHEL we say they are for, with no network, and asked about a small project.
 *
 * The step before cannot be tried yet: an installed `ulsp` updates to nothing the release key has
 * not signed, from nowhere but GitHub, and that key is not here. published.ts tries it afterwards.
 */
import { existsSync, readdirSync } from 'node:fs';
import { join, resolve } from 'node:path';

import { cli } from '../lib/cli.ts';
import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { fail, ok } from '../lib/log.ts';
import { scratchDir } from '../lib/scratch.ts';
import { headerVersion, VERSION_HEADER } from './version-check.ts';

/** A published release to update to, by its pin: any but the one in the tree. */
export const PUBLISHED = '0.6.0';

/**
 * What `ulsp update` says when GitHub refuses a shared runner's address its 61st question in an
 * hour. It has then resolved, verified and spoken to api.github.com, and nothing is broken.
 */
export const RATE_LIMITED = "GitHub's unauthenticated API limit";

export const FIXTURE = 'tests/engine/fixtures/polyglot';

/** The two package formats: the image each is installed in, and its file for a CPU. */
export const PACKAGES = [
  {
    image: 'debian:12-slim@sha256:8fc23199a66929a35c183c2592c022cd5a99f07fd512fc0e1b9cee4b7329fe2c',
    file: (version: string, arch: string) =>
      `ulsp_${version}_${arch === 'arm64' ? 'arm64' : 'amd64'}.deb`,
    install: 'apt-get install -y',
  },
  {
    image: 'almalinux:8@sha256:768bedc30fe0a536adb0a65d2eddb7caad364e514fbddd0ae9e026975f590342',
    file: (version: string, arch: string) =>
      `ulsp-${version}-1.${arch === 'arm64' ? 'aarch64' : 'x86_64'}.rpm`,
    install: "dnf install -y --disablerepo='*'",
  },
] as const;

export class SmokeError extends Error {}

/** Runs `argv` and returns what it printed; throws a SmokeError with all of it when it fails. */
export async function must(
  argv: string[],
  env?: Record<string, string | undefined>,
): Promise<string> {
  const res = await run(argv, REPO_ROOT, env);
  if (res.code !== 0)
    throw new SmokeError(`\`${argv.join(' ')}\` exited ${res.code}:\n${res.stdout}${res.stderr}`);
  return res.stdout;
}

/** The files of `dist` and their SHA256SUMS, where the install scripts look for the latest release. */
async function serve(dist: string) {
  const files = readdirSync(dist);
  const sums = await Promise.all(
    files.map(async (file) => {
      const bytes = await Bun.file(join(dist, file)).arrayBuffer();
      return `${new Bun.CryptoHasher('sha256').update(bytes).digest('hex')}  ${file}\n`;
    }),
  );
  return Bun.serve({
    port: 0,
    hostname: '127.0.0.1',
    fetch(request) {
      const file = new URL(request.url).pathname.replace('/latest/download/', '');
      if (file === 'SHA256SUMS') return new Response(sums.join(''));
      if (files.includes(file)) return new Response(Bun.file(join(dist, file)));
      return new Response('not found', { status: 404 });
    },
  });
}

const windows = process.platform === 'win32';
/** The install script of this system, by its name in the tree and in a release. */
export const INSTALL_SCRIPT = windows ? 'install.ps1' : 'install.sh';

/** Installs from `dist` under `prefix` with this system's script, and returns the binary. */
export async function installFrom(
  dist: string,
  prefix: string,
  version: string,
  flags: string[] = [],
): Promise<string> {
  const server = await serve(dist);
  const from = [windows ? '-BaseUrl' : '--base-url', `http://127.0.0.1:${server.port}`];
  try {
    const script = `scripts/install/${INSTALL_SCRIPT}`;
    const binary = await runInstaller(script, prefix, [...from, ...flags]);
    await expectVersion(binary, version);
    return binary;
  } finally {
    server.stop(true);
  }
}

/** Runs an install script of this system for `prefix`, and returns the binary it is to make. */
export async function runInstaller(script: string, prefix: string, flags: string[] = []) {
  // Windows PowerShell, the one every machine has: `irm … | iex` runs in it.
  const shell = windows ? 'powershell -NoProfile -ExecutionPolicy Bypass -File' : 'sh';
  // A step's shell is PowerShell 7, whose module path the older one inherits and cannot load.
  const env = Object.fromEntries(
    Object.entries(process.env).filter(([key]) => key.toLowerCase() !== 'psmodulepath'),
  );
  const into = [windows ? '-Prefix' : '--prefix', prefix];
  await must([...shell.split(' '), script, ...flags, ...into], env);
  return join(prefix, 'bin', windows ? 'ulsp.exe' : 'ulsp');
}

export async function expectVersion(binary: string, version: string): Promise<void> {
  const said = await must([binary, '--version']);
  if (said !== `${version}\n`)
    throw new SmokeError(`${binary} --version printed ${JSON.stringify(said)}, not ${version}`);
}

/** The user's PATH as the registry has it: no %VAR% expanded, and its kind. */
interface UserPath {
  kind: string;
  value: string;
}

const ENVIRONMENT = 'HKCU\\Environment';
const PATH_VALUE = [ENVIRONMENT, '/v', 'Path'];

/** Of what `reg query` prints of the key, the value; undefined where there is none. */
export function parseUserPath(printed: string): UserPath | undefined {
  const [, kind, value] = /^ +Path +(REG_[A-Z_]+) *(.*?)\r?$/im.exec(printed) ?? [];
  return kind === undefined || value === undefined ? undefined : { kind, value };
}

/**
 * It asks for all of the key, which every user has: `reg query` of the value alone ends with 1 for a
 * PATH that is not there and for one it could not read, and the second would then be deleted at the end.
 */
const userPath = async () => parseUserPath(await must(['reg', 'query', ENVIRONMENT]));

/**
 * Names the prefix in a PATH below: a variable of the user's, which Windows expands or does not. The
 * process that installs has an older value of it, as a terminal that was open when the user changed it.
 */
const PREFIX_VARIABLE = 'ULSP_SMOKE_PREFIX';

/** The PATHs that `-AddToPath` is tried on, and whether it has to add its directory to each. */
const PATHS: ReadonlyArray<UserPath & { adds: boolean }> = [
  // As Windows makes it: its %VAR% name another directory for whoever changes one, and are gone for
  // good when they are written expanded.
  { kind: 'REG_EXPAND_SZ', value: '%USERPROFILE%\\smoke;%SystemRoot%\\smoke', adds: true },
  // The directory is there by another name; and in plain text, where nothing expands it, it is not.
  { kind: 'REG_EXPAND_SZ', value: `%${PREFIX_VARIABLE}%\\bin`, adds: false },
  { kind: 'REG_SZ', value: `%${PREFIX_VARIABLE}%\\bin`, adds: true },
];

/**
 * installFrom() with `-AddToPath`, on each of PATHS. For a runner only: it changes the PATH of who
 * runs it, and a kill leaves it so.
 */
export async function installOnPath(
  dist: string,
  prefix: string,
  version: string,
): Promise<string> {
  // Read first, and nothing is written when that fails: it is what the end puts back. From a file
  // that `reg` wrote: what `reg query` prints is padded, and in the code page of the console.
  const before = await userPath();
  using scratch = scratchDir('ulsp-user-path-');
  const saved = join(scratch.dir, 'environment.reg');
  await must(['reg', 'export', ENVIRONMENT, saved, '/y']);
  process.env[PREFIX_VARIABLE] = `${prefix}-before`;
  const variable = [ENVIRONMENT, '/v', PREFIX_VARIABLE];
  try {
    await must(['reg', 'add', ...variable, '/t', 'REG_SZ', '/d', prefix, '/f']);
    let binary = '';
    for (const { kind, value, adds } of PATHS) {
      await must(['reg', 'add', ...PATH_VALUE, '/t', kind, '/d', value, '/f']);
      binary = await installFrom(dist, prefix, version, ['-AddToPath']);
      const now = await userPath();
      const right = adds ? `${value};${join(prefix, 'bin')}` : value;
      if (now?.kind !== kind || now.value !== right)
        throw new SmokeError(`-AddToPath made of the ${kind} ${value}: ${JSON.stringify(now)}`);
    }
    return binary;
  } finally {
    await must(before ? ['reg', 'import', saved] : ['reg', 'delete', ...PATH_VALUE, '/f']);
    await must(['reg', 'delete', ...variable, '/f']); // an import takes nothing away
  }
}

/** How the answer of updateItself() begins where GitHub refused it. */
export const NOT_TRIED = 'not tried: ';

/** Has `binary` replace itself: with PUBLISHED, or with the newest release, which has to be `newest`. */
export async function updateItself(
  binary: string,
  state: string,
  newest?: string,
): Promise<string> {
  const argv = [binary, 'update', ...(newest === undefined ? ['--version', PUBLISHED] : [])];
  const res = await run(argv, REPO_ROOT, { ...process.env, XDG_STATE_HOME: state });
  if (res.code !== 0 && res.stderr.includes(RATE_LIMITED)) {
    const why = `${NOT_TRIED}${RATE_LIMITED} was hit from this runner's address`;
    if (process.env.GITHUB_ACTIONS) console.log(`::warning::ulsp update ${why}`);
    return why;
  }
  if (res.code !== 0)
    throw new SmokeError(`\`${argv.join(' ')}\` exited ${res.code}:\n${res.stdout}${res.stderr}`);
  await expectVersion(binary, newest ?? PUBLISHED);
  return `replaced itself with ${newest ?? PUBLISHED}`;
}

async function installPackages(dist: string, version: string): Promise<void> {
  for (const { image, file, install } of PACKAGES) {
    const name = file(version, process.arch);
    if (!existsSync(join(dist, name))) throw new SmokeError(`${dist} holds no ${name}`);
    const said = await must([
      'docker',
      ...['run', '--rm', '--network', 'none', '-v', `${dist}:/dist:ro`],
      ...['-v', `${join(REPO_ROOT, FIXTURE)}:/project:ro`, image, 'sh', '-ec'],
      `${install} /dist/${name} >&2 && cp -r /project /tmp/project && cd /tmp/project &&
       ulsp --version && ulsp init --no-marker >&2 && ulsp search parse config`,
    ]);
    if (!said.startsWith(`${version}\n`) || !said.includes('parseConfig'))
      throw new SmokeError(`${name} in ${image} answered, for ulsp ${version}:\n${said}`);
    ok(`${name}: installs in ${image.replace(/@.*/, '')}, and answers`);
  }
}

if (import.meta.main) {
  const { args } = cli({
    usage: 'bun run scripts/release/install-smoke.ts <dist>',
    about: "Install this system's release files from a directory, as their users will.",
    args: [1, 1],
  });
  const dist = resolve(args[0] as string);
  try {
    const version = headerVersion(await Bun.file(`${REPO_ROOT}/${VERSION_HEADER}`).text());
    using scratch = scratchDir('ulsp-install-smoke-');
    const onPath = windows && process.env.GITHUB_ACTIONS !== undefined;
    const binary = await (onPath ? installOnPath : installFrom)(dist, scratch.dir, version);
    ok(`the install script installs ulsp ${version}${onPath ? ', and keeps what PATH has' : ''}`);
    ok(`ulsp update: ${await updateItself(binary, join(scratch.dir, 'state'))}`);
    if (process.platform === 'linux') await installPackages(dist, version);
  } catch (error) {
    if (!(error instanceof SmokeError)) throw error;
    fail(error.message);
    process.exit(1);
  }
}
