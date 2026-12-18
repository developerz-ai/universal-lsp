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

/**
 * GUID and age of the CodeView record ("RSDS") that names an executable's PDB: the
 * one its debug directory points at, as engine/src/crash/handler_win.cpp reads it
 * from the image. Every offset is checked against the file before it is read.
 */
function peGuid(view: DataView, bytes: Uint8Array): string {
  const need = (at: number, size: number) => {
    if (!Number.isInteger(at) || at < 0 || at + size > bytes.length) {
      throw new Error('the Windows executable is cut short or malformed');
    }
    return at;
  };
  const u16 = (at: number) => view.getUint16(need(at, 2), true);
  const u32 = (at: number) => view.getUint32(need(at, 4), true);
  const header = u32(0x3c);
  if (u32(header) !== 0x4550) throw new Error('the Windows executable has no PE header');
  const sections = u16(header + 6);
  const optional = header + 24;
  const magic = u16(optional);
  if (magic !== 0x10b && magic !== 0x20b) {
    throw new Error('the Windows executable has an unknown optional header');
  }
  const directories = optional + (magic === 0x20b ? 112 : 96);
  const IMAGE_DIRECTORY_ENTRY_DEBUG = 6;
  if (u32(directories - 4) <= IMAGE_DIRECTORY_ENTRY_DEBUG) return '';
  const rva = u32(directories + IMAGE_DIRECTORY_ENTRY_DEBUG * 8);
  const size = u32(directories + IMAGE_DIRECTORY_ENTRY_DEBUG * 8 + 4);
  if (rva === 0 || size === 0) return '';
  /** The file offset of an address in the image. */
  const offset = (address: number) => {
    const table = optional + u16(header + 20);
    for (let i = 0; i < sections; i++) {
      const section = table + i * 40;
      const start = u32(section + 12);
      const length = Math.max(u32(section + 8), u32(section + 16));
      if (address >= start && address < start + length) {
        return u32(section + 20) + (address - start);
      }
    }
    throw new Error('the Windows executable has a debug directory in no section');
  };
  const IMAGE_DEBUG_TYPE_CODEVIEW = 2;
  const directory = need(offset(rva), size);
  for (let entry = directory; entry + 28 <= directory + size; entry += 28) {
    if (u32(entry + 12) !== IMAGE_DEBUG_TYPE_CODEVIEW || u32(entry + 16) < 24) continue;
    const record = need(u32(entry + 24), 24);
    if (u32(record) === 0x53445352) return hex(bytes.subarray(record + 4, record + 24)); // RSDS
  }
  return '';
}

/** The build id of an ELF, Mach-O or PE file as the engine prints it; '' when it has none. */
export function buildId(bytes: Uint8Array): string {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const magic = bytes.length >= 64 ? view.getUint32(0, true) : 0;
  if (magic === 0x464c457f) return elfBuildId(view, bytes);
  if (magic === 0xfeedfacf) return machoUuid(view, bytes);
  if ((magic & 0xffff) === 0x5a4d) return peGuid(view, bytes);
  throw new Error('the symbols are neither ELF, Mach-O nor a Windows executable');
}
