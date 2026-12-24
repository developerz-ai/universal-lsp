/** The presets a user can name: CMakePresets.json is the one list. */
import { REPO_ROOT } from './git.ts';

interface PresetFile {
  /** Absent in a file that only includes others. */
  configurePresets?: Array<{ name: string; hidden?: boolean }>;
  testPresets?: Array<Record<string, unknown> & { name: string; configurePreset: string }>;
}

export async function presetNames(root: string = REPO_ROOT): Promise<string[]> {
  const file = (await Bun.file(`${root}/CMakePresets.json`).json()) as PresetFile;
  return (file.configurePresets ?? []).filter((p) => !p.hidden).map((p) => p.name);
}

export class PresetError extends Error {
  constructor(message: string) {
    super(message);
    this.name = 'PresetError';
  }
}

/** What a test preset asks of a run (scripts/ctest.ts). */
export interface TestPreset {
  /** The build tree: `build/<tree>`. */
  tree: string;
  environment: Record<string, string>;
  /** Most workers, whatever the machine has. */
  jobs?: number;
}

/** What `scripts/ctest.ts` does whatever a preset says. */
const EVERY_RUN = JSON.stringify([{ outputOnFailure: true }, 'error', false]);

/** Throws for a preset that says what scripts/ctest.ts would not do. */
export async function testPreset(name: string, root: string = REPO_ROOT): Promise<TestPreset> {
  const file = (await Bun.file(`${root}/CMakePresets.json`).json()) as PresetFile;
  const found = file.testPresets?.find((preset) => preset.name === name);
  if (found === undefined) throw new PresetError(`CMakePresets.json has no test preset '${name}'`);
  const { name: _, configurePreset, output, execution = {}, ...others } = found;
  // The one macro of CMake's that is expanded here: the directory of CMakePresets.json.
  const environment = Object.fromEntries(
    Object.entries((others.environment ?? {}) as object).map(([key, value]) => [
      key,
      typeof value === 'string' ? value.replace(/\$\{sourceDir\}/g, () => root) : value,
    ]),
  );
  delete others.environment;
  const {
    jobs,
    noTestsAction,
    stopOnFailure = false,
    ...more
  } = execution as Record<string, unknown>;
  const unknown = [
    ...Object.keys(others),
    ...Object.keys(more),
    // `$env{X}`, `${presetName}`: CMake's to expand, and a null unsets.
    ...Object.entries(environment)
      .filter(([, value]) => typeof value !== 'string' || value.includes('$'))
      .map(([key]) => `environment.${key}`),
  ];
  if (unknown.length > 0 || JSON.stringify([output, noTestsAction, stopOnFailure]) !== EVERY_RUN)
    throw new PresetError(
      `CMakePresets.json: scripts/ctest.ts does not run by all that test preset '${name}' says` +
        `${unknown.length > 0 ? ` (${unknown.join(', ')})` : ''}. Fix: teach testPreset ` +
        '(scripts/lib/presets.ts), and the run, what it means.',
    );
  return {
    tree: configurePreset,
    environment: environment as Record<string, string>,
    ...(jobs === undefined ? {} : { jobs: jobs as number }),
  };
}
