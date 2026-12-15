import { readFile, writeFile } from "node:fs/promises";

const output = new URL("../../build/web-layout-browser/", import.meta.url);
const { results } = JSON.parse(await readFile(new URL("report.json", output), "utf8"));
const cards = results.map(({ name, issues, tabStops }) => {
  if (!/^[a-z0-9-]+$/.test(name)) throw new Error("Invalid screenshot name");
  const [width, theme, state] = name.split("-");
  return { width, theme, state, name, issues, tabStops };
});
const groups = [...new Set(cards.map((card) => card.state))];
const html = `<!doctype html>
<html lang="en"><meta charset="utf-8"><title>Morph layout review</title>
<style>
body{background:#151b1d;color:#eef4f3;font:15px system-ui;margin:0 3vw 5vw}
nav{position:sticky;top:0;background:#151b1d;padding:1em 0;display:flex;flex-wrap:wrap;gap:1em}
a{color:#9ad9c7;text-transform:capitalize;text-decoration:none}
h2{text-transform:capitalize;scroll-margin:4em}
section{display:grid;grid-template-columns:1440fr 900fr 390fr;gap:1em}
img{display:block;width:100%;margin:.6em 0 1.2em}
@media(max-width:800px){section{display:block}img{max-height:75vh;object-fit:contain;object-position:left}}
</style>
<h1>Morph layout review</h1>
<p>${cards.length} screenshots · Select an image for its original size. See report.json for findings.</p>
<nav>${groups.map((state) => `<a href="#${state}">${state}</a>`).join("")}</nav>
${groups
  .map(
    (state) => `<h2 id="${state}">${state}</h2><section>
${cards
  .filter((card) => card.state === state)
  .map(
    (card) => `<a href="${card.name}.png">
${card.theme} · ${card.width}px · ${Number(card.tabStops)} stops · ${card.issues.length} findings
<img src="${card.name}.png" alt="${card.name}"></a>`,
  )
  .join("")}</section>`,
  )
  .join("")}</html>`;
await writeFile(new URL("index.html", output), html);
