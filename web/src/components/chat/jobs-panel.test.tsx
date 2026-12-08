import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { fireEvent, render, screen, waitFor } from "@testing-library/react";
import { describe, expect, it, vi } from "vitest";
import { useSessionJobs } from "@/hooks/use-session-jobs";
import { api } from "@/lib/api";
import type { ProcessJob } from "@/lib/jobs";
import { JobsButton, JobsPanel } from "./jobs-panel";

const job: ProcessJob = {
  session_id: "proc_build",
  description: "Build the workspace",
  command: "cmake --build build",
  workdir: "/workspace",
  status: "running",
  duration_ms: 61000,
  service: true,
};

function Surface({ session = "session", version = 0 }: { session?: string; version?: number }) {
  const jobs = useSessionJobs(session, false, version);
  return (
    <>
      <JobsButton jobs={jobs} />
      {(jobs.open || jobs.count > 0) && <JobsPanel jobs={jobs} onInspect={vi.fn()} />}
    </>
  );
}

function fixture() {
  const client = new QueryClient({ defaultOptions: { queries: { retry: false, gcTime: 0 } } });
  const view = render(
    <QueryClientProvider client={client}>
      <Surface />
    </QueryClientProvider>,
  );
  return {
    ...view,
    update: (session: string, version = 0) =>
      view.rerender(
        <QueryClientProvider client={client}>
          <Surface session={session} version={version} />
        </QueryClientProvider>,
      ),
  };
}

describe("Web background jobs", () => {
  it("opens the conversation's empty job list from the header", async () => {
    vi.spyOn(api, "listJobs").mockResolvedValue([]);
    fixture();
    expect(screen.queryByRole("complementary", { name: "Background jobs" })).toBeNull();
    fireEvent.click(screen.getByRole("button", { name: "View background jobs" }));
    await screen.findByText("No background jobs in this conversation.");
    fireEvent.click(screen.getByRole("button", { name: "Close background jobs" }));
    expect(screen.queryByRole("complementary", { name: "Background jobs" })).toBeNull();
  });

  it("keeps services visible after the turn and reads complete retained output without folding", async () => {
    vi.spyOn(api, "listJobs").mockResolvedValue([job]);
    const stdout = Array.from({ length: 30 }, (_, index) => `line ${index}`).join("\n");
    const read = vi
      .spyOn(api, "readJob")
      .mockResolvedValue({ ...job, stdout, stderr: "A diagnostic" });
    fixture();
    const toggle = await screen.findByRole("button", { name: "Background jobs: 1 running" });
    expect(toggle.getAttribute("aria-expanded")).toBe("false");
    fireEvent.click(toggle);
    fireEvent.click(await screen.findByRole("button", { name: "Inspect Build the workspace" }));
    await screen.findByText("A diagnostic");
    expect(read).toHaveBeenCalledWith("session", "proc_build");
    expect(screen.getByText(/line 0/).textContent).toBe(stdout);
    expect(screen.queryByText(/Show full output/)).toBeNull();
    expect(screen.getByText("Running · 1m 1s · Service")).toBeTruthy();
    fireEvent.click(screen.getByRole("button", { name: "Back to jobs" }));
    expect(screen.getByRole("list", { name: "Background job list" })).toBeTruthy();
  });

  it("refreshes selected output on completion without losing selection, then retains header access", async () => {
    const list = vi.spyOn(api, "listJobs").mockResolvedValue([job]);
    const read = vi.spyOn(api, "readJob").mockResolvedValue({ ...job, stdout: "Working" });
    const view = fixture();
    fireEvent.click(await screen.findByRole("button", { name: "Background jobs: 1 running" }));
    fireEvent.click(screen.getByRole("button", { name: "Inspect Build the workspace" }));
    await screen.findByText("Working");
    const completed = { ...job, status: "exited", exit_code: 3, stdout: "Final output" };
    list.mockResolvedValue([completed]);
    read.mockResolvedValue(completed);
    view.update("session", 1);
    await screen.findByText("Final output");
    expect(screen.getByText(/Failed.*Exit code 3/)).toBeTruthy();
    expect(screen.getByRole("region", { name: "Selected job" }).textContent).toContain(job.command);
    fireEvent.click(screen.getByRole("button", { name: "Close background jobs" }));
    expect(screen.queryByRole("complementary", { name: "Background jobs" })).toBeNull();
    fireEvent.click(screen.getByRole("button", { name: "View background jobs" }));
    expect(screen.getByText("Final output")).toBeTruthy();
  });

  it("isolates selection and cached output when switching conversations", async () => {
    vi.spyOn(api, "listJobs").mockImplementation(async (session) =>
      session === "session" ? [job] : [],
    );
    vi.spyOn(api, "readJob").mockResolvedValue({ ...job, stdout: "Private job output" });
    const view = fixture();
    fireEvent.click(await screen.findByRole("button", { name: "Background jobs: 1 running" }));
    fireEvent.click(screen.getByRole("button", { name: "Inspect Build the workspace" }));
    await screen.findByText("Private job output");
    view.update("other");
    expect(screen.queryByText("Private job output")).toBeNull();
    fireEvent.click(screen.getByRole("button", { name: "View background jobs" }));
    await screen.findByText("No background jobs in this conversation.");
    expect(screen.queryByRole("region", { name: "Selected job" })).toBeNull();
  });

  it("recovers failed list/output reads with Refresh and labels old runtime jobs unavailable", async () => {
    const unavailable = { ...job, status: "unavailable", service: false };
    const list = vi.spyOn(api, "listJobs").mockRejectedValue(new Error("Offline"));
    const read = vi.spyOn(api, "readJob").mockRejectedValue(new Error("Output unavailable"));
    fixture();
    fireEvent.click(screen.getByRole("button", { name: "View background jobs" }));
    await screen.findByText("Could not load jobs: Offline");
    list.mockResolvedValue([unavailable]);
    fireEvent.click(screen.getByRole("button", { name: "Refresh background jobs" }));
    fireEvent.click(await screen.findByRole("button", { name: "Inspect Build the workspace" }));
    await screen.findByText("Could not load output: Output unavailable");
    read.mockResolvedValue({ ...unavailable, stdout: "Retained result", stdout_truncated: true });
    fireEvent.click(screen.getByRole("button", { name: "Refresh background jobs" }));
    await screen.findByText("Retained result");
    await waitFor(() =>
      expect(screen.queryByText("Could not load output: Output unavailable")).toBeNull(),
    );
    expect(
      screen.getByText("The original runtime is no longer available. Retained results are shown."),
    ).toBeTruthy();
    expect(
      screen.getByText("Only retained output is shown; some output was omitted."),
    ).toBeTruthy();
  });
});
