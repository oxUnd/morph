import { describe, expect, it } from "vitest";
import { formatSessionTitle } from "./utils";

describe("session titles", () => {
  it("presents runtime-generated names as new chats", () => {
    expect(formatSessionTitle("session_ab0123456789cdef")).toBe("New chat");
    expect(formatSessionTitle("session_0123456789abcdef")).toBe("New chat");
  });

  it("keeps explicitly named conversations unchanged", () => {
    expect(formatSessionTitle("Release review")).toBe("Release review");
    expect(formatSessionTitle("session_review")).toBe("session_review");
    expect(formatSessionTitle("New chat")).toBe("New chat");
  });
});

it("uses the server title immediately without opening a transcript or a browser cache", () => {
  const saved = { name: "session_ab0123456789cdef", title: "Fix the sidebar after reload" };
  expect(formatSessionTitle(saved.name, saved.title)).toBe("Fix the sidebar after reload");
  const reloaded = JSON.parse(JSON.stringify(saved));
  expect(formatSessionTitle(reloaded.name, reloaded.title)).toBe("Fix the sidebar after reload");
  expect(formatSessionTitle(saved.name, "")).toBe("New chat");
});
