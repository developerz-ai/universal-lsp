/**
 * A minimal MCP stdio client for QA: one JSON-RPC message per line, requests matched
 * to responses by id, every received line kept for shape checks. Owns the server
 * process — `await using` kills it if a check throws.
 */
import type { Subprocess } from 'bun';
import { OWN_GROUP, track } from '../../lib/cmd.ts';
import type { Json, Obj } from './shapes.ts';

export interface Received {
  at: number;
  raw: string;
  msg: unknown;
}

export class McpClient implements AsyncDisposable {
  readonly proc: Subprocess<'pipe', 'pipe', 'pipe'>;
  readonly received: Received[] = [];
  readonly unparsable: string[] = [];
  private nextId = 1;
  private waiters = new Map<string, (r: Received | null) => void>();
  private pump: Promise<void>;
  /** The server's stdout closed: no answer can come any more. */
  private ended = false;
  stderr = '';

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
    // A server that died answers nothing: its waiters resolve now, not at their timeout.
    this.pump = this.readLines().finally(() => {
      this.ended = true;
      this.abandon();
    });
    void new Response(this.proc.stderr).text().then((t) => {
      this.stderr = t;
    });
  }

  /** Whether the server can still answer: its stdout is open. */
  get open(): boolean {
    return !this.ended;
  }

  get pid(): number {
    return this.proc.pid;
  }

  private async readLines(): Promise<void> {
    const decoder = new TextDecoder();
    let buf = '';
    for await (const chunk of this.proc.stdout) {
      buf += decoder.decode(chunk, { stream: true });
      let nl = buf.indexOf('\n');
      while (nl >= 0) {
        const raw = buf.slice(0, nl).replace(/\r$/, '');
        buf = buf.slice(nl + 1);
        if (raw.trim()) this.accept(raw);
        nl = buf.indexOf('\n');
      }
    }
    if (buf.trim()) this.accept(buf);
  }

  private accept(raw: string): void {
    let msg: unknown;
    try {
      msg = JSON.parse(raw);
    } catch {
      this.unparsable.push(raw);
      return;
    }
    const r = { at: performance.now(), raw, msg };
    this.received.push(r);
    if (!isResponse(msg)) return;
    const key = JSON.stringify((msg as { id?: Json }).id ?? null);
    const w = this.waiters.get(key);
    if (w) {
      this.waiters.delete(key);
      w(r);
    }
  }

  newId(): number {
    return this.nextId++;
  }

  sendRaw(line: string): void {
    try {
      this.proc.stdin.write(`${line}\n`);
      this.proc.stdin.flush();
    } catch (error) {
      // The server is gone: what was sent gets no answer, and its waiter says so.
      if ((error as NodeJS.ErrnoException).code !== 'EPIPE') throw error;
    }
  }

  send(msg: Obj): void {
    this.sendRaw(JSON.stringify(msg));
  }

  notify(method: string, params?: Json): void {
    this.send(
      params === undefined ? { jsonrpc: '2.0', method } : { jsonrpc: '2.0', method, params },
    );
  }

  /** Wait for the response with `id`; null after `timeoutMs` (a cancelled request gets none). */
  wait(id: Json, timeoutMs: number): Promise<Received | null> {
    return new Promise((resolve) => {
      const key = JSON.stringify(id);
      const already = this.received.find(
        (r) => JSON.stringify((r.msg as { id?: Json }).id ?? null) === key && isResponse(r.msg),
      );
      if (already) return resolve(already);
      if (this.ended) return resolve(null);
      const settle = (r: Received | null) => {
        clearTimeout(timer);
        this.waiters.delete(key);
        resolve(r);
      };
      const timer = setTimeout(() => settle(null), timeoutMs);
      this.waiters.set(key, settle);
    });
  }

  /** Send a request and wait for its answer; `ms` is the round trip. */
  async request(
    method: string,
    params?: Json,
    timeoutMs = 30_000,
  ): Promise<{ id: number; ms: number; msg: unknown | null }> {
    const id = this.newId();
    const started = performance.now();
    const body: Obj = { jsonrpc: '2.0', id, method };
    if (params !== undefined) body.params = params;
    this.send(body);
    const r = await this.wait(id, timeoutMs);
    return { id, ms: (r?.at ?? performance.now()) - started, msg: r?.msg ?? null };
  }

  /** Give up on every request in flight: each resolves now, as a timeout would. */
  abandon(): void {
    for (const settle of [...this.waiters.values()]) settle(null);
  }

  /** Close stdin and time the exit, its output read to the end; null if that is not so after `limitMs`. */
  async closeAndTimeExit(limitMs: number): Promise<{ ms: number | null; code: number | null }> {
    const started = performance.now();
    this.proc.stdin.end();
    let timer: ReturnType<typeof setTimeout> | undefined;
    const exited = await Promise.race([
      // A child of the server's may hold the pipe open after it.
      Promise.all([this.proc.exited, this.pump]).then(([code]) => ({ code })),
      new Promise<null>((resolve) => {
        timer = setTimeout(() => resolve(null), limitMs);
      }),
    ]);
    // Or the script goes on for as long as it would have waited.
    clearTimeout(timer);
    if (exited === null) return { ms: null, code: null };
    return { ms: performance.now() - started, code: exited.code };
  }

  async [Symbol.asyncDispose](): Promise<void> {
    if (this.proc.exitCode === null && this.proc.signalCode === null) {
      this.proc.kill('SIGKILL');
      await this.proc.exited;
    }
  }
}

const isResponse = (m: unknown) =>
  typeof m === 'object' && m !== null && ('result' in m || 'error' in m);
