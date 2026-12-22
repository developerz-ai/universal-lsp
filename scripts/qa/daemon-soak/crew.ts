/**
 * Work that ends together. The first part to fail calls `stop`, which tells the others that it
 * is over; its error is thrown once all of them came to their end. So nothing runs on behind the
 * caller's cleanup, and no rejection waits unseen for somebody to await it.
 */
export class Crew {
  private readonly running = new Set<Promise<void>>();
  private failure: { reason: unknown } | null = null;

  constructor(private readonly stop: () => void) {}

  start(part: Promise<unknown>): void {
    const ended: Promise<void> = part
      .then(
        () => undefined,
        (reason: unknown) => {
          this.failure ??= { reason };
          this.stop();
        },
      )
      .finally(() => this.running.delete(ended));
    this.running.add(ended);
  }

  /** Parts started meanwhile are waited for too. */
  async done(): Promise<void> {
    while (this.running.size > 0) await Promise.all(this.running);
    if (this.failure !== null) throw this.failure.reason;
  }
}
