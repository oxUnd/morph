import { QueryClient, QueryClientProvider, useQueryClient } from "@tanstack/react-query";
import { useEffect, useState } from "react";
import { createRoot } from "react-dom/client";
import { FilePanel } from "../src/components/files/file-panel";
import type { FileReference } from "../src/lib/files";
import "../src/styles.css";

const frame = () => new Promise<number>((resolve) => requestAnimationFrame(resolve));
const delay = (milliseconds: number) => new Promise((resolve) => setTimeout(resolve, milliseconds));

function Benchmark() {
  const client = useQueryClient();
  const [session, setSession] = useState("");
  const [selected, setSelected] = useState<FileReference | null>(null);
  const [width, setWidth] = useState(620);
  const [busy, setBusy] = useState(false);
  const [result, setResult] = useState("Choose a tab and layout, then run the benchmark.");
  useEffect(() => {
    fetch("/api/benchmark-config")
      .then((response) => response.json())
      .then((data) => setSession(data.sessionId));
  }, []);
  async function run() {
    setBusy(true);
    try {
      const started = performance.now();
      for (let page = 0; page < 200; page++) {
        const more = [
          ...document.querySelectorAll<HTMLButtonElement>("#file-manager-panel button"),
        ].find((button) => button.textContent?.trim() === "Load more files");
        if (!more) break;
        if (more.disabled) {
          await delay(20);
          page--;
          continue;
        }
        const viewport = document.querySelector<HTMLElement>("[data-file-viewport]");
        const previous = viewport?.dataset.fileCount;
        more.click();
        const deadline = performance.now() + 15000;
        while (performance.now() < deadline) {
          await delay(20);
          if (viewport?.dataset.fileCount !== previous || !more.isConnected || !more.disabled)
            break;
        }
        if (performance.now() >= deadline) throw new Error("Page load timed out");
      }
      const viewport = document.querySelector<HTMLElement>("[data-file-viewport]");
      if (!viewport) throw new Error("File list is not open");
      const loadingMs = performance.now() - started;
      let maximumRows = 0;
      let maximumMedia = 0;
      let maximumThumbnailQueries = 0;
      const frameTimes: number[] = [];
      for (let sample = 0; sample < 180; sample++) {
        const fraction = sample < 90 ? sample / 89 : (179 - sample) / 89;
        const before = await frame();
        viewport.scrollTop = (viewport.scrollHeight - viewport.clientHeight) * fraction;
        const after = await frame();
        frameTimes.push(after - before);
        maximumRows = Math.max(maximumRows, viewport.querySelectorAll("[data-file-row]").length);
        maximumMedia = Math.max(
          maximumMedia,
          viewport.querySelectorAll("img[src],video[src]").length,
        );
        maximumThumbnailQueries = Math.max(
          maximumThumbnailQueries,
          client.getQueryCache().findAll({ queryKey: ["file-thumbnail"] }).length,
        );
      }
      const active = (label: string) =>
        document
          .querySelector<HTMLFieldSetElement>(`fieldset[aria-label="${label}"]`)
          ?.querySelector<HTMLButtonElement>('[aria-pressed="true"]')
          ?.getAttribute("aria-label") ||
        document.querySelector(`fieldset[aria-label="${label}"] [aria-pressed="true"]`)
          ?.textContent;
      const measured = {
        location: active("File location"),
        layout: active("File layout"),
        width,
        files: Number(viewport.dataset.fileCount),
        loadingMs: Math.round(loadingMs),
        maximumRows,
        maximumMedia,
        maximumThumbnailQueries,
        frameP95Ms:
          Math.round(
            frameTimes.sort((left, right) => left - right)[Math.floor(frameTimes.length * 0.95)] *
              100,
          ) / 100,
      };
      if (maximumRows > 60 || maximumMedia > 40)
        throw new Error(`Unbounded rendering: ${JSON.stringify(measured)}`);
      await fetch("/api/benchmark-results", {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify(measured),
      });
      setResult(JSON.stringify(measured, null, 2));
    } catch (error) {
      setResult(String(error));
    } finally {
      setBusy(false);
    }
  }
  return (
    <main className="flex h-screen gap-6 bg-background p-4">
      <div style={{ width }} className="h-full min-h-0 shrink-0 border border-border">
        {session && (
          <FilePanel
            sessionId={session}
            selected={selected}
            onSelect={setSelected}
            onClose={() => setSelected(null)}
          />
        )}
      </div>
      <aside className="max-w-md space-y-4 text-sm">
        <h1 className="font-semibold">Manual Linux file benchmark</h1>
        <p>
          For Workspace, open linux-files before running. Current session uses registered Linux file
          fixtures.
        </p>
        <div className="flex gap-3">
          <button type="button" onClick={() => setWidth(280)}>
            Panel 280
          </button>
          <button type="button" onClick={() => setWidth(620)}>
            Panel 620
          </button>
        </div>
        <button
          type="button"
          disabled={busy || !session || !!selected}
          onClick={() => void run()}
          className="rounded bg-primary px-4 py-2 text-primary-foreground"
        >
          {busy ? "Benchmark running…" : "Run benchmark"}
        </button>
        <pre className="whitespace-pre-wrap" aria-live="polite">
          {result}
        </pre>
      </aside>
    </main>
  );
}

createRoot(document.getElementById("root") as HTMLElement).render(
  <QueryClientProvider client={new QueryClient({ defaultOptions: { queries: { retry: false } } })}>
    <Benchmark />
  </QueryClientProvider>,
);
