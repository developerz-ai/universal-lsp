import { parseConfig } from "./config";
import { log } from "./log";

export function main(): void {
  const config = parseConfig("ulsp.toml");
  log(config.path);
}
