import { parseConfig } from "../src/config";

describe("parseConfig", () => {
  it("reads the path", () => {
    parseConfig("a");
  });
});
