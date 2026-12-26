// One agent's session with a code index, as an agent opens it: `<tool> serve --mcp` started in the
// project, spoken to over stdin and stdout.
import { type ChildProcessWithoutNullStreams, spawn } from 'node:child_process';

interface Message {
  id?: number;
  method?: string;
  result?: { content?: { text?: string }[]; isError?: boolean };
  error?: { message: string };
}
interface Waiting {
  resolve: (message: Message) => void;
  reject: (error: Error) => void;
}
const TIMEOUT_MS = 3 * 60_000;
/** A server that has not ended this long after its input closed is stopped. */
const CLOSE_MS = 5_000;

/** Whole lines of a stream that arrives in pieces. */
export function lines(each: (line: string) => void) {
  let rest = '';
  return (piece: string) => {
    const parts = (rest + piece).split('\n');
    rest = parts.pop() ?? '';
    for (const line of parts) if (line.trim()) each(line);
  };
}

export class Session implements AsyncDisposable {
  readonly #process: ChildProcessWithoutNullStreams;
  readonly #waiting = new Map<number, Waiting>();
  readonly #cwd: string;
  readonly #exited: Promise<void>;
  #id = 0;
  #errors = '';

  private constructor(bin: string, cwd: string, env: Record<string, string>) {
    this.#cwd = cwd;
    this.#process = spawn(bin, ['serve', '--mcp'], { cwd, env, stdio: 'pipe' });
    this.#process.stdout.setEncoding('utf8').on(
      'data',
      lines((line) => this.#take(JSON.parse(line))),
    );
    this.#process.stderr.setEncoding('utf8').on('data', (text: string) => {
      this.#errors = (this.#errors + text).slice(-2000);
    });
    this.#process.stdin.on('error', () => {}); // the exit below says why
    this.#exited = new Promise((resolve) => {
      this.#process.on('close', () => resolve());
    });
    this.#process.on('error', (error) => this.#end(error.message));
    this.#process.on('exit', (code) => this.#end(`the session ended (${code})`));
  }

  /** Ready for its first question. */
  static async open(bin: string, cwd: string, env: Record<string, string>): Promise<Session> {
    const session = new Session(bin, cwd, env);
    try {
      const { error } = await session.#ask('initialize', {
        protocolVersion: '2025-06-18',
        capabilities: {},
        clientInfo: { name: 'bench', version: '1' },
      });
      if (error) throw new Error(`initialize: ${error.message}`);
    } catch (error) {
      await session[Symbol.asyncDispose]();
      throw error;
    }
    session.#send({ method: 'notifications/initialized' });
    return session;
  }

  /** Closes the server's input, which ends it, and waits until it is gone. */
  async [Symbol.asyncDispose]() {
    this.#process.stdin.end();
    const timer = setTimeout(() => this.#process.kill('SIGKILL'), CLOSE_MS);
    await this.#exited;
    clearTimeout(timer);
  }

  /** One question: the text of its answer, and how long it took. */
  async call(name: string, args: object): Promise<{ ms: number; text: string }> {
    const asked = performance.now();
    const { result, error } = await this.#ask('tools/call', { name, arguments: args });
    const ms = performance.now() - asked;
    const text = (result?.content ?? []).map((part) => part.text ?? '').join('\n');
    if (error || result?.isError)
      throw new Error(`${name} ${JSON.stringify(args)}: ${error?.message ?? text}`);
    return { ms, text };
  }

  #send(message: object) {
    this.#process.stdin.write(`${JSON.stringify({ jsonrpc: '2.0', ...message })}\n`);
  }
  #ask(method: string, params: object): Promise<Message> {
    const id = ++this.#id;
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => this.#end(`${method}: no answer`), TIMEOUT_MS);
      const done =
        <T>(settle: (value: T) => void) =>
        (value: T) => {
          clearTimeout(timer);
          this.#waiting.delete(id);
          settle(value);
        };
      this.#waiting.set(id, { resolve: done(resolve), reject: done(reject) });
      this.#send({ id, method, params });
    });
  }
  #take({ id, method, ...rest }: Message) {
    if (id === undefined) return; // a notification
    if (method === undefined) this.#waiting.get(id)?.resolve(rest);
    else {
      const roots = [{ uri: `file://${this.#cwd}`, name: 'project' }];
      this.#send({ id, result: method === 'roots/list' ? { roots } : {} });
    }
  }
  #end(why: string) {
    const error = new Error(`${why}. ${this.#errors}`);
    for (const { reject } of [...this.#waiting.values()]) reject(error);
  }
}
