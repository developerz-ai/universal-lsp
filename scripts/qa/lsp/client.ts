/**
 * A minimal LSP stdio client for QA: `Content-Length` framing, requests matched to
 * responses by id, server-to-client requests answered with null. Owns the server
 * process — `await using` kills it if a check throws.
 */
import type { Subprocess } from 'bun';
import { OWN_GROUP, track } from '../../lib/cmd.ts';
import { QaError } from '../lib/stats.ts';

interface Message {
  id?: number | string;
  method?: string;
  result?: unknown;
  error?: { code: number; message: string };
}

/** The server's process ended under a request, by a crash as a rule. */
export class ServerEnded extends QaError {}

interface Waiter {
  done(m: Message): void;
  ended(error: ServerEnded): void;
}

export class LspClient implements AsyncDisposable {
  readonly proc: Subprocess<'pipe', 'pipe', 'pipe'>;
  private nextId = 1;
  private waiters = new Map<number, Waiter>();
  /** Whether the last request got an answer, an error included, before its deadline. */
  answered = true;
  private stderr = '';

  constructor(argv: string[], cwd: string, env: Record<string, string>) {
    this.proc = Bun.spawn(argv, {
      cwd,
      env: { ...process.env, ...env },
      stdin: 'pipe',
      stdout: 'pipe',
      stderr: 'pipe',
      detached: OWN_GROUP,
    });
    void track(this.proc, this.proc.exited);
    void this.pump().then(() => this.over());
    void new Response(this.proc.stderr).text().then((t) => {
      this.stderr = t;
    });
  }

  private async pump(): Promise<void> {
    let buf = new Uint8Array(0);
    const sep = new TextEncoder().encode('\r\n\r\n');
    const find = (b: Uint8Array) => {
      outer: for (let i = 0; i + sep.length <= b.length; i++) {
        for (let j = 0; j < sep.length; j++) if (b[i + j] !== sep[j]) continue outer;
        return i;
      }
      return -1;
    };
    for await (const chunk of this.proc.stdout) {
      const next = new Uint8Array(buf.length + chunk.length);
      next.set(buf);
      next.set(chunk, buf.length);
      buf = next;
      for (;;) {
        const end = find(buf);
        if (end < 0) break;
        const header = new TextDecoder().decode(buf.subarray(0, end));
        const len = Number(/Content-Length:\s*(\d+)/i.exec(header)?.[1]);
        if (!Number.isFinite(len)) throw new QaError(`LSP frame without Content-Length: ${header}`);
        if (buf.length < end + 4 + len) break;
        const body = new TextDecoder().decode(buf.subarray(end + 4, end + 4 + len));
        buf = buf.slice(end + 4 + len);
        this.accept(JSON.parse(body) as Message);
      }
    }
  }

  /** Nobody answers any more: who waits hears of it at once, and not at the deadline. */
  private async over(): Promise<void> {
    const code = await this.proc.exited;
    const how = this.proc.signalCode ?? `exit ${code}`;
    for (const waiter of this.waiters.values()) waiter.ended(new ServerEnded(`ended: ${how}`));
    this.waiters.clear();
  }

  private accept(m: Message): void {
    if (m.method !== undefined && m.id !== undefined) {
      this.send({ jsonrpc: '2.0', id: m.id, result: null }); // workDoneProgress/create etc.
      return;
    }
    if (typeof m.id !== 'number') return;
    const w = this.waiters.get(m.id);
    if (w) {
      this.waiters.delete(m.id);
      w.done(m);
    }
  }

  private send(msg: object): void {
    const body = new TextEncoder().encode(JSON.stringify(msg));
    this.proc.stdin.write(`Content-Length: ${body.length}\r\n\r\n`);
    this.proc.stdin.write(body);
    this.proc.stdin.flush();
  }

  /** `params` undefined is omitted: JSON-RPC allows no `params`, not `null` (`shutdown`, `exit`). */
  notify(method: string, params?: unknown): void {
    this.send(
      params === undefined ? { jsonrpc: '2.0', method } : { jsonrpc: '2.0', method, params },
    );
  }

  /** The result, or a QaError naming the method on an error response or timeout. */
  request(method: string, params?: unknown, timeoutMs = 60_000): Promise<unknown> {
    const id = this.nextId++;
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        this.waiters.delete(id);
        this.answered = false;
        reject(new QaError(`LSP ${method} got no answer in ${timeoutMs} ms\n${this.stderr}`));
      }, timeoutMs);
      this.waiters.set(id, {
        done: (m) => {
          clearTimeout(timer);
          this.answered = true;
          if (m.error) reject(new QaError(`LSP ${method}: ${m.error.code} ${m.error.message}`));
          else resolve(m.result);
        },
        ended: (error) => {
          clearTimeout(timer);
          reject(new ServerEnded(`LSP ${method}: the server ${error.message}`));
        },
      });
      if (this.proc.exitCode !== null || this.proc.signalCode !== null) return void this.over();
      this.send(
        params === undefined
          ? { jsonrpc: '2.0', id, method }
          : { jsonrpc: '2.0', id, method, params },
      );
    });
  }

  /**
   * Waits until every folder's index is whole. Before that the server refuses what is read as all
   * there is (`references`), and says for the rest that it may be wrong.
   */
  async settle(): Promise<void> {
    const attempts = 20;
    for (let i = 0; i < attempts; i++) {
      const params = { timeoutMs: 60_000 };
      const done = (await this.request('ulsp/settle', params, 120_000)) as { settled?: boolean };
      if (done?.settled) return;
    }
    throw new QaError(`ulsp/settle: the index is not whole after ${attempts} minutes`);
  }

  /**
   * `shutdown`, `exit`, stdin EOF, then the exit status within `exitTimeoutMs`.
   * A server still running after that throws, so the caller's disposal kills it
   * instead of the run hanging on a process that will never exit.
   */
  async shutdown(exitTimeoutMs = 10_000): Promise<void> {
    await this.request('shutdown');
    this.notify('exit');
    this.proc.stdin.end();
    let timer: ReturnType<typeof setTimeout> | undefined;
    const exited = await Promise.race([
      this.proc.exited.then((code) => ({ code })),
      new Promise<null>((resolve) => {
        timer = setTimeout(() => resolve(null), exitTimeoutMs);
      }),
    ]);
    clearTimeout(timer);
    if (exited === null) {
      throw new QaError(
        `the server is still running ${exitTimeoutMs} ms after shutdown + exit + stdin EOF; ` +
          `LSP wants it gone. stderr: ${this.stderr.trim().slice(-300)}`,
      );
    }
    // A server that answered everything and then died uncleanly did not pass:
    // LSP's own contract is exit 0 after `shutdown` + `exit`.
    const code = exited.code;
    if (code !== 0 || this.proc.signalCode !== null) {
      throw new QaError(
        `the server exited ${code}${this.proc.signalCode ? ` (${this.proc.signalCode})` : ''} ` +
          `after shutdown + exit; LSP wants 0. stderr: ${this.stderr.trim().slice(-300)}`,
      );
    }
  }

  async [Symbol.asyncDispose](): Promise<void> {
    if (this.proc.exitCode === null && this.proc.signalCode === null) {
      this.proc.kill('SIGKILL');
      await this.proc.exited;
    }
  }
}
