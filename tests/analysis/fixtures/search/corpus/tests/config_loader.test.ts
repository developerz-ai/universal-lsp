import { loadConfig } from "../src/config/loader";

function loadConfigFixture(): string {
  return "{}";
}

describe("loadConfig", () => {
  it("loads", () => {
    loadConfig(loadConfigFixture());
  });
});
