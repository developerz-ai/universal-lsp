export class SessionManager {
  createSession(user: string): string {
    return user;
  }

  destroySession(id: string): void {}

  refreshToken(id: string): string {
    return id;
  }
}

/** Verifies a password against its stored hash. */
export function verifyPassword(password: string, hash: string): boolean {
  return hashPassword(password) === hash;
}

export function hashPassword(password: string): string {
  return password;
}
