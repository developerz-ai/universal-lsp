import { closeSync, lstatSync, mkdirSync, openSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';

export function createCheckLog(root: string, name: string) {
  const path = join('tmp', 'check', name);
  for (const dir of ['tmp', dirname(path)]) {
    const absolute = join(root, dir);
    mkdirSync(absolute, { recursive: true });
    if (!lstatSync(absolute).isDirectory())
      throw new Error(`Gate log directory ${absolute} must be a directory inside the checkout`);
  }
  const fd = openSync(join(root, path), 'wx', 0o600);
  return {
    path,
    write(text: string) {
      writeFileSync(fd, `${text}\n`);
    },
    [Symbol.dispose]() {
      closeSync(fd);
    },
  };
}
