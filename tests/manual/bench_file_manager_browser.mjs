#!/usr/bin/env node
// Opt-in real-browser checks. Run only against the isolated manual fixture API.
import assert from "node:assert/strict";
import { mkdir, writeFile } from "node:fs/promises";
import { fileURLToPath, pathToFileURL } from "node:url";
import { parseArgs } from "node:util";

const { values } = parseArgs({ options: {
  url: { type: "string", default: "http://127.0.0.1:5178/bench/file-manager.html" },
  "executable-path": { type: "string" },
  "playwright-module": { type: "string" },
} });
const moduleUrl = values["playwright-module"] ? pathToFileURL(values["playwright-module"]).href
  : new URL("../../build/file-manager-benchmark/browser-tools/node_modules/playwright/index.mjs", import.meta.url).href;
const { chromium } = await import(moduleUrl);
const output = new URL("../../build/file-manager-benchmark/browser/", import.meta.url);
await mkdir(output, { recursive: true });
const browser = await chromium.launch({ headless: true, executablePath: values["executable-path"] });
const results = [];
try {
  for (const width of [620, 280]) {
    for (const location of ["Current session", "Workspace", "Outputs"]) {
      for (const thumbnails of [false, true]) {
        const context = await browser.newContext({ viewport: { width: 1440, height: 1000 } });
        try {
          const page = await context.newPage();
          const errors = [];
          const requests = [];
          page.on("pageerror", (error) => errors.push(error.message));
          page.on("response", (response) => {
            if (response.status() >= 400 && new URL(response.url()).pathname.startsWith("/api/"))
              errors.push(`${response.status()} ${new URL(response.url()).pathname}`);
          });
          page.on("request", (request) => requests.push(new URL(request.url())));
          await page.goto(values.url);
          await page.locator("[data-file-row]").first().waitFor();
          if (width === 280) await page.getByRole("button", { name: "Panel 280", exact: true }).click();
          if (location !== "Current session") await page.getByRole("button", { name: location, exact: true }).click();
          if (location === "Workspace") await page.getByRole("button", { name: "linux-files", exact: true }).dblclick();
          await page.waitForFunction(({ scope }) => {
            const viewport = document.querySelector("[data-file-viewport]");
            return Number(viewport?.getAttribute("data-file-count")) === (scope === "Current session" ? 50 : 200);
          }, { scope: location });
          if (thumbnails) await page.getByRole("button", { name: "Thumbnail list view", exact: true }).click();
          await page.waitForFunction(() => document.querySelectorAll("[data-file-row]").length > 0);
          if (location === "Current session" && thumbnails) {
            await page.waitForFunction(() => [...document.querySelectorAll('img[src^="blob:"]')].some((image) => image.complete && image.naturalWidth > 0));
          }
          const initialRows = await page.locator("[data-file-row]").count();
          assert(initialRows < 60, `Initial row count is unbounded: ${initialRows}`);
          const bounds = await page.locator("#file-manager-panel").evaluate((panel) => ({
            width: panel.clientWidth, scrollWidth: panel.scrollWidth,
          }));
          assert(bounds.scrollWidth <= bounds.width + 1, `Panel overflow: ${JSON.stringify(bounds)}`);
          await page.evaluate(() => { window.__retiredFileMedia = [...document.querySelectorAll("img[src],video[src]")]; });
          const baselineRequests = requests.length;
          await page.getByRole("button", { name: "Run benchmark", exact: true }).click();
          await page.waitForFunction(() => {
            const text = document.querySelector('pre[aria-live="polite"]')?.textContent ?? "";
            return text.trim().startsWith("{") || text.startsWith("Error:");
          }, undefined, { timeout: 180_000 });
          const text = await page.locator('pre[aria-live="polite"]').innerText();
          assert(text.trim().startsWith("{"), text);
          const measured = JSON.parse(text);
          assert.equal(measured.files, location === "Workspace" ? 8000 : 1200);
          assert(measured.maximumRows < 60, `Mounted too many rows: ${measured.maximumRows}`);
          assert(measured.maximumThumbnailQueries < 80, `Retained thumbnail queries: ${measured.maximumThumbnailQueries}`);
          if (thumbnails && location !== "Workspace") assert(measured.maximumMedia > 0, "No media actually loaded");
          const viewport = page.locator("[data-file-viewport]");
          await viewport.evaluate((element) => { element.scrollTop = element.scrollHeight; });
          await page.waitForFunction(() => (window.__retiredFileMedia ?? []).every((element) =>
            !element.isConnected && !element.hasAttribute("src") && (!(element instanceof HTMLVideoElement) || element.paused)));
          const nativeMedia = requests.slice(baselineRequests).filter((url) => url.pathname.endsWith("/files/content")).length;
          const screenshot = `${location.toLowerCase().replaceAll(" ", "-")}-${width}-${thumbnails ? "thumbnails" : "list"}.png`;
          await page.screenshot({ path: fileURLToPath(new URL(screenshot, output)) });
          await page.evaluate(() => { window.__retiredFileMedia = null; });
          const cdp = await context.newCDPSession(page);
          await cdp.send("HeapProfiler.collectGarbage");
          const heap = await cdp.send("Runtime.getHeapUsage");
          await cdp.detach();
          assert.deepEqual(errors, [], `Browser errors: ${errors.join("; ")}`);
          const result = { ...measured, browser: browser.version(), initialRows, nativeMediaRequests: nativeMedia,
            retiredMediaReleased: true, jsHeapMiB: Math.round(heap.usedSize / 1024 / 1024 * 100) / 100,
            apiRequests: requests.filter((url) => url.pathname.startsWith("/api/")).length, screenshot };
          results.push(result);
          await writeFile(new URL("results.json", output), JSON.stringify(results, null, 2) + "\n");
          console.log(JSON.stringify(result));
        } finally { await context.close(); }
      }
    }
  }
} finally { await browser.close(); }
