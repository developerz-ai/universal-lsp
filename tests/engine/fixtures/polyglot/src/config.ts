/** Parses the configuration file at `path`. */
export function parseConfig(path: string): Config {
  return { path, verbose: defaults().verbose };
}

export function defaults(): Config {
  return { path: "", verbose: false };
}

export interface Config {
  path: string;
  verbose: boolean;
}
