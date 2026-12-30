import { describe, expect, it } from 'bun:test';

import { LspClient, ServerEnded } from './client.ts';

/** A server that answers `shutdown` and then exits with `code` on `exit` (null: never). */
const fakeServer = (code: number | null) => [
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
    if (msg.method === 'exit') ${code === null ? 'setInterval(() => {}, 1000)' : `process.exit(${code})`};
    const body = JSON.stringify({ jsonrpc: '2.0', id: msg.id, result: null });
    process.stdout.write('Content-Length: ' + Buffer.byteLength(body) + '\\r\\n\\r\\n' + body);
  }
});
process.stdin.on('end', () => {});`,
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

  // A server that acknowledges shutdown but never exits must not hang the run:
  // the wait is bounded, and disposal then kills it.
  it('fails the run when the server outlives `exit` and stdin EOF', async () => {
    const client = new LspClient(fakeServer(null), process.cwd(), {});
    try {
      await expect(client.shutdown(200)).rejects.toThrow(/still running 200 ms after/);
    } finally {
      await client[Symbol.asyncDispose]();
    }
    expect(client.proc.signalCode).toBe('SIGKILL');
  });
});

describe('LspClient.request', () => {
  // A crash is not a slow answer: who asked hears of it at once, and which signal it was.
  it('fails at once when the server ends under it, and for whoever asks later', async () => {
    const dies = [
      process.execPath,
      '-e',
      `process.stdin.once('data', () => process.kill(process.pid, 'SIGKILL'));`,
    ];
    await using client = new LspClient(dies, process.cwd(), {});
    const asked = client.request('textDocument/hover', {}, 60_000);
    await expect(asked).rejects.toThrow(ServerEnded);
    await expect(client.request('shutdown', undefined, 60_000)).rejects.toThrow(/SIGKILL/);
  });
});
