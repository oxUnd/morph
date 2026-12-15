#!/usr/bin/env node
// Use a disposable local admin account and an empty session. Screenshots contain visible data.
import assert from "node:assert/strict";
import { mkdir, writeFile } from "node:fs/promises";
import { pathToFileURL } from "node:url";
import { parseArgs } from "node:util";

const { values } = parseArgs({
  options: {
    url: { type: "string", default: "http://127.0.0.1:5173" },
    "api-url": { type: "string" },
    "executable-path": { type: "string" },
    "playwright-module": { type: "string" },
  },
});
const { TEST_AUTH, SID } = process.env;
assert(TEST_AUTH && SID, "Set TEST_AUTH and SID for a disposable local admin session");
const origin = new URL(values.url).origin;
const api = new URL(values["api-url"] ?? origin).origin;
for (const url of [origin, api]) assert(["localhost", "127.0.0.1"].includes(new URL(url).hostname));
const { chromium } = await import(
  values["playwright-module"]
    ? pathToFileURL(values["playwright-module"]).href
    : new URL("../../build/canvas-browser-tools/node_modules/playwright/index.mjs", import.meta.url)
        .href
);
const output = new URL("../../build/web-layout-browser/", import.meta.url);
await mkdir(output, { recursive: true });
const browser = await chromium.launch({ executablePath: values["executable-path"] });
const results = [];
const errors = [];

function inspect() {
  const issues = [];
  const scrolls = (el) =>
    el.scrollHeight > el.clientHeight + 1 && /auto|scroll/.test(getComputedStyle(el).overflowY);
  if (document.documentElement.scrollWidth > innerWidth) issues.push("Document overflow");
  for (const el of document.querySelectorAll('button, input, textarea, select, [role="textbox"]')) {
    const r = el.getBoundingClientRect();
    if (!r.width || !r.height || getComputedStyle(el).visibility !== "visible") continue;
    const name =
      el.getAttribute("aria-label") || el.title || el.textContent.trim().slice(0, 40) || el.tagName;
    if (
      el.matches("button") &&
      (el.scrollWidth > el.clientWidth + 2 || el.scrollHeight > el.clientHeight + 2)
    )
      issues.push("Content exceeds button: " + name);
    if (el.matches("textarea") && parseFloat(getComputedStyle(el).paddingLeft) < 4)
      issues.push("Missing text inset: " + name);
    if (!el.closest("[data-canvas-world]") && (r.right < 0 || r.left > innerWidth)) {
      let container = el.parentElement;
      while (
        container &&
        !(
          /auto|scroll/.test(getComputedStyle(container).overflowX) &&
          container.scrollWidth > container.clientWidth
        )
      )
        container = container.parentElement;
      if (!container) issues.push("Offscreen control: " + name);
    }
  }
  for (const card of document.querySelectorAll("[data-canvas-item]")) {
    const body = card.querySelector("textarea")?.closest("[data-canvas-control]");
    if (body && scrolls(body) && [...body.querySelectorAll("*")].some(scrolls))
      issues.push("Nested card scrolling: " + card.getAttribute("aria-label"));
  }
  return [...new Set(issues)];
}

async function check(page, name, ready) {
  await ready.waitFor();
  await page.evaluate(() => document.fonts.ready);
  const path = new URL(name + ".png", output);
  await page.screenshot({ path: path.pathname, animations: "disabled" });
  const issues = await page.evaluate(inspect);
  const seen = new Set();
  for (let i = 0; i < 100; i++) {
    await page.keyboard.press("Tab");
    const focused = await page.evaluate(async () => {
      await new Promise((resolve) => requestAnimationFrame(() => requestAnimationFrame(resolve)));
      const el = document.activeElement;
      if (el === document.body) return null;
      const rect = el.getBoundingClientRect(),
        style = getComputedStyle(el);
      const label = el.getAttribute("aria-label") || el.title || el.tagName;
      const index = [...document.querySelectorAll("*")].indexOf(el);
      if (rect.right <= 0 || rect.left >= innerWidth || rect.bottom <= 0 || rect.top >= innerHeight)
        return [index, "Offscreen focus: " + label];
      const offset = parseFloat(style.outlineOffset) + parseFloat(style.outlineWidth);
      if (style.outlineStyle !== "none" && offset > 0) {
        for (let a = el.parentElement; a; a = a.parentElement) {
          const s = getComputedStyle(a),
            q = a.getBoundingClientRect();
          if (
            (s.overflowX !== "visible" &&
              (rect.left - offset < q.left - 0.5 || rect.right + offset > q.right + 0.5)) ||
            (s.overflowY !== "visible" &&
              (rect.top - offset < q.top - 0.5 || rect.bottom + offset > q.bottom + 0.5))
          )
            return [index, "Check focus clipping: " + label + " " + offset + " " + a.className];
        }
      }
      return [index, null];
    });
    if (!focused) continue;
    if (seen.has(focused[0])) break;
    seen.add(focused[0]);
    if (focused[1]) issues.push(focused[1]);
  }
  results.push({ name, tabStops: seen.size, issues: [...new Set(issues)] });
  console.log(name, seen.size, JSON.stringify([...new Set(issues)]));
}

async function visit(width, theme) {
  const page = await browser.newPage({
    viewport: { width, height: 900 },
    locale: "en-US",
    reducedMotion: "reduce",
  });
  page.setDefaultTimeout(6000);
  const prefix = width + "-" + theme + "-";
  const button = (name) => page.getByRole("button", { name, exact: true }).first();
  page.on("pageerror", (e) => errors.push(prefix + e.message));
  if (api !== origin)
    await page.route(origin + "/api/**", (r) =>
      r.continue({
        url: api + new URL(r.request().url()).pathname + new URL(r.request().url()).search,
      }),
    );
  await page.addInitScript(
    ({ origin, theme }) => {
      if (location.origin !== origin) return;
      localStorage.setItem("morph_locale", "en");
      localStorage.setItem("morph_theme", theme);
    },
    { origin, theme },
  );
  try {
    await page.goto(origin);
    await check(page, prefix + "home", page.locator('a[href="/signin"]').first());
    await page.goto(origin + "/signin");
    await check(page, prefix + "signin", page.locator('input[type="password"]').first());
    await page.evaluate((token) => localStorage.setItem("morph_token", token), TEST_AUTH);
    const task = {
      id: "task",
      kind: "generation",
      title: "Agent task",
      modality: "text",
      settings: { operation: "agent" },
      status: "completed",
      prompt: "Review this result",
      x: 40,
      y: 40,
      width: 360,
      height: 320,
      active_version: "old",
      versions: [
        {
          id: "old",
          prompt: "Original",
          created_at: 1,
          text: "Review the retained output and its supporting details.\n\n".repeat(30),
        },
      ],
    };
    await page.route(origin + "/api/canvas/" + encodeURIComponent(SID), (r) =>
      r.fulfill({
        json: {
          role: "owner",
          workflow_api: true,
          nodes: [
            {
              id: "board",
              revision: "r",
              updated_at: 1,
              meta: { format: "morph.canvas", version: 1, items: [task] },
            },
          ],
        },
      }),
    );
    for (const [path, ready] of [
      ["settings", page.locator("#interface-language")],
      ["admin", button("Usage")],
      ["workspace", page.locator("main")],
      ["sessions/" + encodeURIComponent(SID), button("Files")],
    ]) {
      await page.goto(origin + "/" + path);
      await check(page, prefix + path.split("/")[0], ready);
    }
    await button("Files").click();
    const panel = page.locator("#file-manager-panel");
    await panel.getByRole("button", { name: "Workspace", exact: true }).first().click();
    await check(page, prefix + "files", panel.locator("[data-file-row]").first());
    await panel.getByRole("button", { name: "Close files" }).click();
    await button("Canvas").click();
    const card = page.locator('[data-canvas-item="task"]');
    await check(page, prefix + "canvas", card);
    await card.getByRole("button", { name: "Expand generation controls" }).click();
    await check(
      page,
      prefix + "task",
      card.getByRole("textbox", { name: "Agent task instructions" }),
    );
  } finally {
    await page.close();
  }
}
try {
  for (const theme of ["light", "dark"])
    for (const width of [1440, 900, 390]) {
      try {
        await visit(width, theme);
      } catch (e) {
        errors.push(width + " " + theme + " " + e.message);
        console.error(errors.at(-1));
      }
    }
} finally {
  await browser.close();
  await writeFile(new URL("report.json", output), JSON.stringify({ results, errors }, null, 2));
}
await import("./web-layout-gallery.mjs");
assert.equal(errors.length, 0, "Incomplete browser audit. See report.json");
assert(!results.some((r) => r.issues.length), "Review layout findings in report.json");
