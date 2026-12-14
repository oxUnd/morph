#!/usr/bin/env node
/* Isolated production-component checks; no real accounts, model calls or backend writes. */
import assert from "node:assert/strict";
import { mkdir, writeFile } from "node:fs/promises";
import { fileURLToPath, pathToFileURL } from "node:url";
import { parseArgs } from "node:util";

const { values } = parseArgs({ options: {
  url: { type: "string", default: "http://127.0.0.1:5185/bench/canvas-layout.html" },
  "executable-path": { type: "string" },
  "playwright-module": { type: "string" },
} });
const moduleUrl = values["playwright-module"] ? pathToFileURL(values["playwright-module"]).href
  : new URL("../../build/canvas-browser-tools/node_modules/playwright/index.mjs", import.meta.url).href;
const { chromium } = await import(moduleUrl);
const output = new URL("../../build/canvas-layout-browser/", import.meta.url);
await mkdir(output, { recursive: true });
const browser = await chromium.launch({ headless: true, executablePath: values["executable-path"] });
const results = [];

async function dimensions(card) {
  return card.evaluate((element) => {
    const zoom = Number(element.closest("[data-canvas-world]").dataset.zoom);
    const rect = element.getBoundingClientRect();
    const image = element.querySelector("img");
    const media = image.getBoundingClientRect();
    return {
      width: rect.width / zoom,
      height: rect.height / zoom,
      mediaWidth: media.width / zoom,
      mediaHeight: media.height / zoom,
      ratio: image.naturalWidth / image.naturalHeight,
      radius: Number.parseFloat(getComputedStyle(element).borderTopLeftRadius),
    };
  });
}
async function connections(page) {
  await page.waitForFunction(() => {
    const world = document.querySelector("[data-canvas-world]");
    const zoom = Number(world?.dataset.zoom);
    const source = document.querySelector('[data-canvas-item="wide"]')?.getBoundingClientRect();
    const target = document.querySelector('[data-canvas-item="target"]')?.getBoundingClientRect();
    const path = world?.querySelector("path")?.getAttribute("d")?.match(/-?[\d.]+/g)?.map(Number);
    return source && target && path && Math.abs(path[1] - source.height / zoom / 2) < 1
      && Math.abs(path[7] - target.height / zoom / 2) < 1;
  });
}
function imageFits(value) {
  assert(Math.abs(value.mediaWidth / value.mediaHeight - value.ratio) < 0.01,
    `Image frame adds letterboxing: ${JSON.stringify(value)}`);
}
try {
  for (const width of [1440, 900]) {
    const context = await browser.newContext({ viewport: { width, height: 1000 } });
    try {
      const page = await context.newPage();
      page.setDefaultTimeout(10_000);
      const errors = [];
      page.on("pageerror", (error) => errors.push(error.message));
      await page.route("**/api/**", async (route) => {
        errors.push(`Unexpected backend request: ${route.request().url()}`);
        await route.abort();
      });
      await page.goto(values.url);
      await page.getByRole("button", { name: "Canvas", exact: true }).click();
      const card = page.locator('[data-canvas-item="wide"]');
      await card.locator("img").waitFor();
      await page.waitForFunction(() => document.querySelector('[data-canvas-item="wide"] img')?.naturalWidth === 1400);
      await connections(page);
      const collapsed = await dimensions(card);
      imageFits(collapsed);
      assert(collapsed.height < 250, `Collapsed card retained fixed height: ${collapsed.height}`);
      assert(collapsed.radius <= 4, `Card corners are too large: ${collapsed.radius}`);
      await page.screenshot({ path: fileURLToPath(new URL(`collapsed-${width}.png`, output)) });
      const retained = await card.locator("img").elementHandle();
      await card.getByRole("button", { name: "Expand generation controls" }).click();
      await connections(page);
      const expanded = await dimensions(card);
      imageFits(expanded);
      assert(expanded.height > collapsed.height + 70, "Expanding controls did not grow the card");
      assert(await retained.evaluate((image) => image.isConnected), "Folding replaced the image element");
      await card.getByRole("button", { name: "Collapse generation controls" }).click();
      await connections(page);
      assert(Math.abs((await dimensions(card)).height - collapsed.height) < 1, "Collapse did not restore fitted height");
      const stored = await page.evaluate(() => window.canvasFixtureSnapshot());
      assert.equal(stored.dirty, false, "Measuring/folding dirtied the board");
      assert.equal(stored.items.find((item) => item.id === "wide").height, 440, "Measuring overwrote stored geometry");

      const zoom = page.getByRole("textbox", { name: "Canvas zoom percentage" });
      await zoom.fill("150");
      await zoom.press("Enter");
      await connections(page);
      assert(Math.abs((await dimensions(card)).height - collapsed.height) < 1, "Zoom changed world geometry");
      await page.getByRole("button", { name: "Fit all canvas items" }).click();
      await card.getByRole("button", { name: "Select image generation" }).click();
      const properties = page.getByRole("button", { name: "Close properties" });
      if (await properties.isVisible()) await properties.click();
      await page.getByRole("button", { name: "Fit all canvas items" }).click();
      const toolbar = await page.getByRole("toolbar", { name: "Selected canvas items" }).boundingBox();
      assert(toolbar.height <= 32, `Selection toolbar grew to ${toolbar.height}px`);

      await card.getByRole("button", { name: "Review image versions" }).click();
      const review = page.getByRole("dialog", { name: "Compare versions" });
      await review.getByRole("img").first().waitFor();
      const bounds = await review.boundingBox();
      assert(bounds.width <= 738 && bounds.height < 440, `Oversized comparison: ${JSON.stringify(bounds)}`);
      await page.screenshot({ path: fileURLToPath(new URL(`compare-${width}.png`, output)) });
      await review.getByRole("button", { name: "Close version review" }).click();
      await review.waitFor({ state: "hidden" });
      assert.equal(await card.getByRole("button", { name: "Select image generation" }).getAttribute("aria-pressed"), "true", "Comparison click reached canvas selection");

      await card.getByRole("button", { name: "Review image versions" }).click();
      await review.getByRole("combobox", { name: "Right version" }).click();
      await page.getByRole("option", { name: "Version 2", exact: true }).click();
      assert.match(await review.getByRole("combobox", { name: "Left version" }).innerText(), /Version 1/);
      await review.getByRole("combobox", { name: "Image comparison mode" }).click();
      await page.getByRole("option", {name:"Before / after slider"}).click();
      await review.getByRole("slider", {name:"Before after split"}).waitFor();
      await review.getByRole("region", { name: "Right comparison" }).getByRole("button", { name: "Use this version" }).click();
      await review.getByRole("button", { name: "Close version review" }).click();
      await review.waitFor({ state: "hidden" });
      await page.waitForFunction(() => document.querySelector('[data-canvas-item="wide"] img')?.naturalHeight === 900);
      await connections(page);
      const portrait = await dimensions(card);
      imageFits(portrait);
      assert(portrait.height > collapsed.height * 2, "Switching to portrait did not update card height");
      await card.getByRole("button", { name: "Resize canvas item" }).press("Shift+ArrowRight");
      await connections(page);
      imageFits(await dimensions(card));
      await page.screenshot({ path: fileURLToPath(new URL(`canvas-${width}.png`, output)) });
      await card.getByRole("button", { name: "Expand generation controls" }).click();
      await card.getByRole("textbox", { name: "Generation node prompt" }).fill("画布长文本输入".repeat(10));
      await page.locator('[data-canvas-item="target"]').getByRole("button", { name: "Select image generation" }).press("Enter");
      const panel = page.getByRole("complementary", { name: "Canvas properties" });
      if (!await panel.isVisible()) await page.getByRole("button", { name: "Open item properties" }).click();
      const inputs = panel.getByRole("region", { name: "Generation inputs" });
      await inputs.getByRole("combobox", { name: /Reference role for 画布/ }).waitFor();
      for (const size of [width, 390]) {
        await page.setViewportSize({ width: size, height: 800 });
        await panel.getByText("Settings", { exact: true }).click();
        const fits = await inputs.evaluate((section) => {
          const scroller = section.closest("aside").lastElementChild;
          const bounds = scroller.getBoundingClientRect();
          return scroller.scrollWidth <= scroller.clientWidth &&
            [...section.querySelectorAll("button, input, li span")].every((control) => {
              const rect = control.getBoundingClientRect();
              return rect.left >= bounds.left && rect.right <= bounds.right;
            });
        });
        assert(fits, `Properties controls overflow at ${size}px`);
      }
      assert.deepEqual(errors, []);
      results.push({ viewport: width, collapsed, expanded, portrait, toolbarHeight: toolbar.height, comparison: bounds, closeByPointer: true });
      console.log(JSON.stringify(results.at(-1)));
    } finally {
      await context.close();
    }
  }
  await writeFile(new URL("results.json", output), `${JSON.stringify(results, null, 2)}\n`);
} finally {
  await browser.close();
}
