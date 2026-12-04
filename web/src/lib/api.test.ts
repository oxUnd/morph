import { afterEach, describe, expect, it, vi } from "vitest";
import { api } from "./api";
import { clearAuth, setAuth } from "./auth";

afterEach(() => vi.unstubAllGlobals());

describe("session creation", () => {
  it("leaves default names to runtime across repeated and concurrent creations", async () => {
    let sequence = 0;
    const fetch = vi.fn().mockImplementation(async () => {
      sequence += 1;
      return new Response(JSON.stringify({ id: `ses_${sequence}` }), { status: 201 });
    });
    vi.stubGlobal("fetch", fetch);

    const first = await api.createSession();
    const others = await Promise.all([api.createSession(), api.createSession()]);
    expect(new Set([first, ...others].map((session) => session.id)).size).toBe(3);
    for (const [, init] of fetch.mock.calls) {
      expect(JSON.parse(init.body)).toEqual({ model: "default" });
    }
  });

  it("preserves a caller's explicit session name", async () => {
    const fetch = vi
      .fn()
      .mockResolvedValue(new Response(JSON.stringify({ id: "ses_named" }), { status: 201 }));
    vi.stubGlobal("fetch", fetch);
    await api.createSession("Release review");
    expect(JSON.parse(fetch.mock.calls[0]?.[1].body)).toEqual({
      name: "Release review",
      model: "default",
    });
  });
});

describe("API errors", () => {
  it("shows the server explanation instead of the generic error code", async () => {
    vi.stubGlobal(
      "fetch",
      vi.fn().mockResolvedValue(
        new Response(
          JSON.stringify({
            error: "bad_request",
            message: "invalid username or password",
          }),
          { status: 400 },
        ),
      ),
    );
    await expect(api.install("operator", "fixture-password")).rejects.toMatchObject({
      status: 400,
      message: "invalid username or password",
    });
  });

  it("keeps an error code when the response has no explanation", async () => {
    vi.stubGlobal(
      "fetch",
      vi.fn().mockResolvedValue(
        new Response(
          JSON.stringify({
            error: "already_installed",
          }),
          { status: 409 },
        ),
      ),
    );
    await expect(api.install("operator", "fixture-password")).rejects.toMatchObject({
      status: 409,
      message: "already_installed",
    });
  });
});

it("fetches file content with header authentication and escaped paths", async () => {
  setAuth("test-token", "fixture");
  const fetch = vi.fn().mockResolvedValue(new Response("file data"));
  vi.stubGlobal("fetch", fetch);
  try {
    const data = await api.fileContent("ses_files", { root: "workspace", path: "demo/a&b.txt" });
    expect(await data.text()).toBe("file data");
    expect(fetch.mock.calls[0]?.[0]).toContain("path=demo%2Fa%26b.txt");
    expect(fetch.mock.calls[0]?.[0]).not.toContain("test-token");
    expect(fetch.mock.calls[0]?.[1].headers.get("Authorization")).toBe("Bearer test-token");
  } finally {
    clearAuth();
  }
});
