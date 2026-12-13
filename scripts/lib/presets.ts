/** The configure presets a user can name — CMakePresets.json is the one list. */
import { REPO_ROOT } from './git.ts';

interface PresetFile {
  /** Absent in a file that only includes others. */
  configurePresets?: Array<{ name: string; hidden?: boolean }>;
}

export async function presetNames(root: string = REPO_ROOT): Promise<string[]> {
  const file = (await Bun.file(`${root}/CMakePresets.json`).json()) as PresetFile;
  return (file.configurePresets ?? []).filter((p) => !p.hidden).map((p) => p.name);
}
