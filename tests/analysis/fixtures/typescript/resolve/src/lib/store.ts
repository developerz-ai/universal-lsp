export class Store {
  get(key: string): string {
    return key;
  }

  put(key: string): void {
    this.get(key);
  }
}
