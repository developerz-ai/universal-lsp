import { describe, expect, it } from 'bun:test';

import { LspClient } from './client.ts';

/** A server that answers `shutdown` and then exits with `code` on `exit`. */
const fakeServer = (code: number) => [
  process.execPath,
  '-e',
  `let buf = '';
process.stdin.on('data', (d) => {
  buf += d.toString();
  for (;;) {
    const head = buf.indexOf('\\r\\n\\r\\n');
    if (head < 0) return;
    const len = Number(/Content-Length: (\\d+)/.exec(buf.slice(0, head))[1]);
    if (buf.length < head + 4 + len) return;
    const msg = JSON.parse(buf.slice(head + 4, head + 4 + len));
    buf = buf.slice(head + 4 + len);
    if (msg.method === 'exit') process.exit(${code});
    const body = JSON.stringify({ jsonrpc: '2.0', id: msg.id, result: null });
    process.stdout.write('Content-Length: ' + Buffer.byteLength(body) + '\\r\\n\\r\\n' + body);
  }
});`,
];

describe('LspClient.shutdown', () => {
  it('resolves when the server exits 0 after `exit`', async () => {
    await using client = new LspClient(fakeServer(0), process.cwd(), {});
    await client.shutdown();
  });

  it('fails the run when the server exits nonzero after `exit`, naming the code', async () => {
    await using client = new LspClient(fakeServer(3), process.cwd(), {});
    await expect(client.shutdown()).rejects.toThrow(/exited 3/);
  });
});
