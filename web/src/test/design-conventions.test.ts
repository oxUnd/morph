import { expect, it } from "vitest";
import css from "../styles.css?raw";

const sources = import.meta.glob<string>(["../**/*.tsx", "!../**/*.test.tsx", "!../test/**"], {
  eager: true,
  query: "?raw",
  import: "default",
});

it("keeps long-running Chat and Canvas tasks from continuously repainting decorations", () => {
  const sheet = new CSSStyleSheet();
  sheet.replaceSync(css);
  const effects = new Map<string, CSSStyleDeclaration>();
  function collect(rules: CSSRuleList) {
    for (const rule of rules) {
      if (rule instanceof CSSStyleRule) effects.set(rule.selectorText, rule.style);
      else if (rule instanceof CSSGroupingRule) collect(rule.cssRules);
    }
  }
  collect(sheet.cssRules);
  for (const selector of [
    ".working-label",
    ".working-dot",
    ".canvas-generation-glow::after",
    ".canvas-generation-scan",
  ]) {
    const style = effects.get(selector);
    expect(style?.animation, selector).toBeTruthy();
    expect(style?.animation, selector).not.toContain("infinite");
    expect(style?.animationIterationCount, selector).not.toBe("infinite");
  }
});

it("routes shared UI through the design system", () => {
  expect(Object.keys(sources)).toContain("../components/canvas/canvas-card.tsx");
  expect(Object.keys(sources)).toContain("../pages/admin-page.tsx");
  const problems: string[] = [];
  for (const [file, source] of Object.entries(sources)) {
    function reject(pattern: RegExp, hint: string) {
      for (const match of source.matchAll(pattern)) {
        const line = source.slice(0, match.index).split("\n").length;
        problems.push(`${file}:${line} — ${hint} (${match[0].slice(-55)})`);
      }
    }
    reject(/text-\[\d+(?:\.\d+)?(?:px|rem)\]/g, "Use a theme text role");
    reject(
      /\b(?:bg|text|ring|border|fill|stroke)-(?:slate|gray|zinc|neutral|stone|red|orange|amber|yellow|lime|green|emerald|teal|cyan|sky|blue|indigo|violet|purple|fuchsia|pink|rose)-\d+\b/g,
      "Use a semantic theme color",
    );
    if (file.startsWith("../components/ui/")) continue;
    reject(
      /<(?:select|dialog|Popover\.(?:Portal|Content))\b/g,
      "Use NativeSelect, Dialog or PopoverContent",
    );
    reject(/<(?:input|textarea)\b/g, "Use Input or Textarea for form controls");
    reject(/\b(?:fontSize|fontFamily)\s*:\s*["'0-9]/g, "Use shared typography tokens");
    reject(/<Button\b(?:[^<>]|=>)*?aria-label="Close /g, "Use CloseButton");
    reject(
      /<Button\b(?:[^<>]|=>)*?className="(?:[^"]*\s)?(?:size|h)-\d+\b/g,
      "Choose a Button size",
    );
    reject(
      /\[&>button\]:(?:h-|size-|text-|rounded)/g,
      "Choose the control's variant instead of styling its internals",
    );
    reject(
      /\bdata-slot="(?:button|panel-title|panel-header|dialog|popover)"/g,
      "Use the existing primitive",
    );
  }
  expect(problems).toEqual([]);
});

function luminance(hex: string) {
  const [red, green, blue] = [1, 3, 5].map((i) => {
    const channel = Number.parseInt(hex.slice(i, i + 2), 16) / 255;
    return channel <= 0.04045 ? channel / 12.92 : ((channel + 0.055) / 1.055) ** 2.4;
  });
  return red * 0.2126 + green * 0.7152 + blue * 0.0722;
}

it("provides readable primary and destructive labels in both themes", () => {
  for (const selector of [":root", ".dark"]) {
    const block = css.split(`${selector} {`)[1].split("}")[0];
    const color = (name: string) => {
      const hex = block.match(new RegExp(`--${name}: (#[a-f0-9]+);`, "i"))?.[1];
      if (!hex) throw new Error(`Missing ${selector} --${name}`);
      return luminance(hex.length === 4 ? hex.replace(/[a-f0-9]/gi, "$&$&") : hex);
    };
    for (const role of ["primary", "destructive"]) {
      const a = color(role);
      const b = color(`${role}-foreground`);
      expect(
        (Math.max(a, b) + 0.05) / (Math.min(a, b) + 0.05),
        `${selector} ${role}`,
      ).toBeGreaterThanOrEqual(4.5);
    }
  }
});
