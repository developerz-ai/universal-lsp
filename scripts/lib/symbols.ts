/**
 * Reading a build's identity out of its symbols: the same bytes
 * engine/src/crash/unwind_*.cpp reads out of the running executable.
 */
import { existsSync } from 'node:fs';
import { join } from 'node:path';

import { Glob } from 'bun';

/** What each platform's debug archive holds (scripts/release/package.ts), best first. */
const SYMBOLS = ['ulsp.debug', 'ulsp.dSYM/Contents/Resources/DWARF/ulsp', 'ulsp.exe'];

/** The symbols file somewhere under `dir`; for Windows the executable, its PDB beside it. */
export function findSymbols(dir: string): string {
  for (const name of SYMBOLS) {
    for (const prefix of ['', '*/', '*/bin/']) {
      const [found] = [...new Glob(prefix + name).scanSync({ cwd: dir })];
      if (found) return join(dir, found);
      if (prefix === '' && existsSync(join(dir, name))) return join(dir, name);
    }
  }
  throw new Error(`no ${SYMBOLS.join(', ')} under ${dir}`);
}

const hex = (bytes: Uint8Array) => Buffer.from(bytes).toString('hex');

/** GNU build id: the note in a 64-bit little-endian ELF's .note.gnu.build-id section. */
function elfBuildId(view: DataView, bytes: Uint8Array): string {
  const sections = Number(view.getBigUint64(0x28, true));
  const size = view.getUint16(0x3a, true);
  const count = view.getUint16(0x3c, true);
  const SHT_NOTE = 7;
  const NT_GNU_BUILD_ID = 3;
  for (let i = 0; i < count; i++) {
    const header = sections + i * size;
    if (view.getUint32(header + 4, true) !== SHT_NOTE) continue;
    let at = Number(view.getBigUint64(header + 0x18, true));
    const end = at + Number(view.getBigUint64(header + 0x20, true));
    while (at + 12 <= end) {
      const nameSize = view.getUint32(at, true);
      const dataSize = view.getUint32(at + 4, true);
      const data = at + 12 + ((nameSize + 3) & ~3);
      const name = new TextDecoder().decode(bytes.subarray(at + 12, at + 12 + nameSize));
      if (view.getUint32(at + 8, true) === NT_GNU_BUILD_ID && name === 'GNU\0') {
        return hex(bytes.subarray(data, data + dataSize));
      }
      at = data + ((dataSize + 3) & ~3);
    }
  }
  return '';
}

/** LC_UUID of a thin 64-bit Mach-O. */
function machoUuid(view: DataView, bytes: Uint8Array): string {
  const LC_UUID = 0x1b;
  let at = 32;
  for (let i = view.getUint32(16, true); i > 0; i--) {
    if (view.getUint32(at, true) === LC_UUID) return hex(bytes.subarray(at + 8, at + 24));
    at += view.getUint32(at + 4, true);
  }
  return '';
}

/** GUID and age of the CodeView record ("RSDS") that names an executable's PDB. */
function peGuid(bytes: Uint8Array): string {
  const at = Buffer.from(bytes.buffer, bytes.byteOffset, bytes.byteLength).indexOf('RSDS');
  return at < 0 ? '' : hex(bytes.subarray(at + 4, at + 24));
}

/** The build id of an ELF, Mach-O or PE file as the engine prints it; '' when it has none. */
export function buildId(bytes: Uint8Array): string {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const magic = bytes.length >= 64 ? view.getUint32(0, true) : 0;
  if (magic === 0x464c457f) return elfBuildId(view, bytes);
  if (magic === 0xfeedfacf) return machoUuid(view, bytes);
  if ((magic & 0xffff) === 0x5a4d) return peGuid(bytes);
  throw new Error('the symbols are neither ELF, Mach-O nor a Windows executable');
}
