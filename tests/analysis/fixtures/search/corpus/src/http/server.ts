import { Router } from "./router";
import { handleError } from "./handlers";

export class HttpServer {
  private router: Router;

  constructor() {
    this.router = new Router();
  }

  start(): void {}

  stop(): void {}

  handleRequest(path: string): void {
    routeRequest(this.router, path);
  }
}

export function createServer(): HttpServer {
  return new HttpServer();
}

/** Routes an incoming request to its handler. */
export function routeRequest(router: Router, path: string): void {
  try {
    router.match(path);
  } catch (e) {
    handleError(e);
  }
}
