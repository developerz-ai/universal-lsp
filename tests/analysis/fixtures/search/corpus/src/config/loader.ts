import { readFileSync } from "fs";

export interface Config {
  port: number;
  host: string;
}

/** Loads the configuration file from disk and parses it. */
export function loadConfig(path: string): Config {
  return parseConfig(readText(path));
}

/** Parses raw configuration text into a Config. */
export function parseConfig(text: string): Config {
  return JSON.parse(text);
}

export function readText(path: string): string {
  return readFileSync(path, "utf8");
}

export class ConfigValidator {
  validate(config: Config): boolean {
    return this.validatePort(config.port);
  }

  validatePort(port: number): boolean {
    return port > 0;
  }
}
