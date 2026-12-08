export * from "./text/index";
export { pad, padded as padRight } from "./pad";

export function slugify(s: string): string {
  return s.toLowerCase();
}
