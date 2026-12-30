/**
 * How much stack the threads of a Linux binary get. musl, which the published one links, reads it
 * from the binary's PT_GNU_STACK and gives 128 KiB where that says nothing; glibc, which every test
 * here runs on, gives 8 MiB. So the file that ships is the one to ask.
 */

/** What cmake/ReleaseStatic.cmake has the linker write. */
export const THREAD_STACK = 1024 * 1024;

const PT_GNU_STACK = 0x6474e551;

/** The bytes `binary`, a 64-bit little-endian ELF file, asks for; 0 where it says nothing. */
export function threadStack(binary: Buffer): number {
  if (binary.length < 64 || binary.toString('latin1', 0, 6) !== '\x7fELF\x02\x01') {
    throw new Error('no 64-bit little-endian ELF file');
  }
  const headers = Number(binary.readBigUInt64LE(0x20));
  const size = binary.readUInt16LE(0x36);
  const count = binary.readUInt16LE(0x38);
  for (let at = headers; at < headers + size * count; at += size) {
    if (binary.readUInt32LE(at) === PT_GNU_STACK) return Number(binary.readBigUInt64LE(at + 0x28));
  }
  return 0;
}
