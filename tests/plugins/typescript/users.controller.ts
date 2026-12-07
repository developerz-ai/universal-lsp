import { Controller, Get } from "@nestjs/common";
import type { Repository } from "./repository";

export interface User {
  id: number;
  name: string;
}

export type UserId = User["id"];

@Entity("users")
export class UserRecord {
  readonly id: number = 0;
}

@Controller("users")
export class UsersController {
  constructor(private readonly repo: Repository<User>) {}

  @Get(":id")
  async show(id: UserId): Promise<User> {
    return this.repo.find(id);
  }
}

const region: string = process.env.AWS_REGION ?? "eu-west-1";
const token = Deno.env.get("API_TOKEN");
const rows = supabase.from("profiles").select("*");

test.only("shows a user", () => {});
