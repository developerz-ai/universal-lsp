import { main } from "./main";

export function log(message: string): void {
  console.log(message);
}

export function restart(): void {
  main();
}
