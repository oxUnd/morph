import { afterEach, describe, expect, it, vi } from "vitest";
import { api } from "./api";
import { clearAuth, getToken, setAuth } from "./auth";
import { emptyCanvas } from "./canvas";

afterEach(() => vi.unstubAllGlobals());

it("requests older sidebar pages by offset and forwards cancellation", async () => {
  const fetch = vi.fn().mockImplementation(async () => new Response("{}"));
  vi.stubGlobal("fetch", fetch);
  const controller = new AbortController();
  await api.listSessions();
  await api.listSessions(100, controller.signal);
  await api.listSessions(50, controller.signal, "视频 & 100%_+");
  await api.getSession("older / one", controller.signal);
  expect(fetch.mock.calls.map(([url]) => url)).toEqual([
    "/api/sessions?limit=100",
    "/api/sessions?limit=100&offset=100",
    "/api/sessions?limit=50&q=%E8%A7%86%E9%A2%91%20%26%20100%25_%2B&offset=50",
    "/api/sessions/older%20%2F%20one",
  ]);
  controller.abort();
  expect(fetch.mock.calls[1][1].signal.aborted).toBe(true);
  expect(fetch.mock.calls[2][1].signal.aborted).toBe(true);
  expect(fetch.mock.calls[3][1].signal.aborted).toBe(true);
});

it("persists versioned canvas documents through authenticated, encoded session routes", async () => {
  setAuth("canvas-token", "fixture");
  const fetch = vi.fn().mockImplementation(async () => new Response("{}"));
  vi.stubGlobal("fetch", fetch);
  try {
    const document = emptyCanvas();
    await api.listCanvas("session / one");
    await api.createCanvas("session / one", document);
    await api.saveCanvas("session / one", "node&one", document);
    expect(fetch.mock.calls.map(([url]) => url)).toEqual([
      "/api/canvas/session%20%2F%20one",
      "/api/canvas/session%20%2F%20one",
      "/api/canvas/session%20%2F%20one",
    ]);
    expect(fetch.mock.calls[1][1].method).toBe("PUT");
    expect(fetch.mock.calls[2][1].method).toBe("PUT");
    expect(fetch.mock.calls[2][1].body).toBe(JSON.stringify(document));
    expect(fetch.mock.calls[2][1].headers.get("Authorization")).toBe("Bearer canvas-token");
  } finally {
    clearAuth();
  }
});

it("uses a separate capability header for public sharing without cookies or account credentials", async () => {
  setAuth("private-account-token", "fixture");
  const fetch = vi.fn().mockResolvedValue(new Response("{}"));
  vi.stubGlobal("fetch", fetch);
  try {
    const id = `shr_${"a".repeat(64)}`;
    await api.publicShare(id);
    const [url, init] = fetch.mock.calls[0];
    expect(url).toBe("/api/public/share");
    expect(url).not.toContain(id);
    expect(init.headers.get("Authorization")).toBe(`Share ${id}`);
    expect(init.credentials).toBe("omit");
    expect(init.cache).toBe("no-store");
    fetch.mockResolvedValue(new Response("{}", { status: 401 }));
    await expect(api.publicShare(id)).rejects.toMatchObject({ status: 401 });
    expect(getToken()).toBe("private-account-token");
  } finally {
    clearAuth();
  }
});

it("bounds file-index requests and forwards cancellation through authenticated endpoints", async () => {
  setAuth("file-index-token", "fixture");
  const fetch = vi.fn().mockImplementation(async () => new Response("{}"));
  vi.stubGlobal("fetch", fetch);
  const signal = new AbortController().signal;
  try {
    await api.listArtifacts("session with spaces", 50, signal);
    await api.listFileMessages("session with spaces", 42, signal);
    await api.listMentionFiles("session with spaces", { uploads: 8, artifacts: 12 }, signal);
    expect(fetch.mock.calls.map(([url]) => url)).toEqual([
      "/api/sessions/session%20with%20spaces/artifacts?limit=50&offset=50",
      "/api/sessions/session%20with%20spaces/messages?limit=50&file_refs=1&before=42",
      "/api/sessions/session%20with%20spaces/files/mentions?uploads=8&artifacts=12",
    ]);
    for (const [, init] of fetch.mock.calls) {
      expect(init.signal).toBe(signal);
      expect(init.headers.get("Authorization")).toBe("Bearer file-index-token");
    }
  } finally {
    clearAuth();
  }
});

it("reads job lists and retained process output through authenticated session-scoped endpoints", async () => {
  setAuth("jobs-token", "fixture");
  const fetch = vi.fn().mockImplementation(async () => new Response("[]"));
  vi.stubGlobal("fetch", fetch);
  try {
    await api.listJobs("session with spaces");
    await api.readJob("session with spaces", "proc_a&b");
    expect(fetch.mock.calls.map(([url]) => url)).toEqual([
      "/api/sessions/session%20with%20spaces/jobs",
      "/api/sessions/session%20with%20spaces/jobs/proc_a%26b",
    ]);
    expect(fetch.mock.calls[1]?.[1].headers.get("Authorization")).toBe("Bearer jobs-token");
  } finally {
    clearAuth();
  }
});

describe("session creation", () => {
  it("renames a session through the existing authenticated update endpoint", async () => {
    setAuth("rename-token", "fixture");
    const fetch = vi.fn().mockResolvedValue(new Response("{}"));
    vi.stubGlobal("fetch", fetch);
    try {
      await api.renameSession("ses_named", "雪纳瑞设计");
      const [url, init] = fetch.mock.calls[0];
      expect(url).toBe("/api/sessions/ses_named");
      expect(init.method).toBe("PATCH");
      expect(JSON.parse(init.body)).toEqual({ name: "雪纳瑞设计" });
      expect(init.headers.get("Authorization")).toBe("Bearer rename-token");
    } finally {
      clearAuth();
    }
  });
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

it("builds native file URLs without exposing the login token", () => {
  setAuth("private-fixture-token", "fixture");
  try {
    const url = api.fileStreamUrl(
      "/api/sessions/s/files/content?root=output&path=a%26b.mp4",
      "version #2",
    );
    expect(url).toContain("path=a%26b.mp4&version=version%20%232");
    expect(url).not.toContain("private-fixture-token");
  } finally {
    clearAuth();
  }
});

it("uploads raw file bytes with authenticated headers and an escaped filename", async () => {
  setAuth("upload-token", "fixture");
  const file = new File(["\u0000binary"], "报告 #1.txt");
  const fetch = vi
    .fn()
    .mockResolvedValue(
      new Response(JSON.stringify({ path: "uploads/test/报告 #1.txt" }), { status: 201 }),
    );
  vi.stubGlobal("fetch", fetch);
  try {
    await api.uploadFile("ses_files", file);
    const [url, init] = fetch.mock.calls[0];
    expect(url).toContain("/api/sessions/ses_files/files?name=");
    expect(new URL(url, "http://test").searchParams.get("name")).toBe(file.name);
    expect(init.body).toBe(file);
    expect(init.headers.get("Content-Type")).toBe("application/octet-stream");
    expect(init.headers.get("Authorization")).toBe("Bearer upload-token");
    expect(url).not.toContain("upload-token");
  } finally {
    clearAuth();
  }
});

it("requests a real MP4 clip from the chosen source range and crop", async () => {
  const source = new File(["source bytes"], "source.webm");
  const fetch = vi
    .fn()
    .mockResolvedValue(new Response(JSON.stringify({ path: "uploads/clip.mp4" }), { status: 201 }));
  vi.stubGlobal("fetch", fetch);
  await api.uploadFile("session", source, {
    start: 2.5,
    end: 7,
    crop: { x: 25, y: 10, width: 50, height: 80 },
  });
  const [url, init] = fetch.mock.calls[0];
  const params = new URL(url, "http://test").searchParams;
  expect(Object.fromEntries(params)).toEqual({
    name: "source-clip-2.500-7.000s.mp4",
    clip_start: "2.5",
    clip_end: "7",
    crop_x: "25",
    crop_y: "10",
    crop_width: "50",
    crop_height: "80",
  });
  expect(init.body).toBe(source);
});

it("saves and cancels server feedback using authenticated PUT requests", async () => {
  setAuth("feedback-token", "fixture");
  const fetch = vi.fn().mockImplementation(async (_url, init) => new Response(init.body));
  vi.stubGlobal("fetch", fetch);
  try {
    expect(await api.setResponseFeedback("ses/test", "7.digest", "up")).toEqual({ rating: "up" });
    expect(await api.setResponseFeedback("ses/test", "7.digest", null)).toEqual({ rating: null });
    expect(fetch.mock.calls[0]?.[0]).toBe("/api/sessions/ses%2Ftest/responses/7.digest/feedback");
    for (const [, init] of fetch.mock.calls) {
      expect(init.method).toBe("PUT");
      expect(init.headers.get("Authorization")).toBe("Bearer feedback-token");
    }
  } finally {
    clearAuth();
  }
});

it("does not clear a replacement login when an earlier feedback request returns 401", async () => {
  setAuth("old-token", "alice");
  let finish!: (response: Response) => void;
  vi.stubGlobal(
    "fetch",
    vi.fn().mockReturnValue(
      new Promise((resolve) => {
        finish = resolve;
      }),
    ),
  );
  const save = api.setResponseFeedback("session", "7.digest", "up");
  setAuth("new-token", "bob");
  finish(new Response('{"error":"expired"}', { status: 401 }));
  await expect(save).rejects.toMatchObject({ status: 401 });
  expect(getToken()).toBe("new-token");
  clearAuth();
});

it("loads the next history page with the persisted sequence cursor", async () => {
  const fetch = vi.fn().mockImplementation(
    async () =>
      new Response(
        JSON.stringify({
          items: [],
          has_more: false,
          next_before_sequence: 0,
          limit: 100,
        }),
      ),
  );
  vi.stubGlobal("fetch", fetch);
  await api.listMessages("session", 100, 76);
  expect(fetch.mock.calls[0]?.[0]).toBe("/api/sessions/session/messages?limit=100&before=76");
});
