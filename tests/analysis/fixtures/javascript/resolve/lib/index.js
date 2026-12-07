export function greet(name) {
  return name;
}

export class Greeter {
  hello() {
    return greet("x");
  }
}
