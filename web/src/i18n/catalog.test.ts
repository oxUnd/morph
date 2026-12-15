import { expect, it } from "vitest";
import { apiMessage, locale } from "@/i18n";
import english from "./en/messages.json";
import values from "./en/values.json";

it("uses English and keeps unknown API diagnostics intact", () => {
  expect(locale()).toBe("en");
  expect(apiMessage("already_installed")).toBe("Morph has already been set up.");
  expect(apiMessage("custom provider error")).toBe("custom provider error");
});

it("keeps the English catalog keys and interpolation parameters in all resources", () => {
  const catalogs = import.meta.glob<Record<string, string>>("./*/{messages,values}.json", {
    eager: true,
    import: "default",
  });
  const parameters = (text: string) => text.match(/{{[^}]+}}/g)?.sort() ?? [];
  for (const [file, catalog] of Object.entries(catalogs)) {
    const reference: Record<string, string> = file.endsWith("values.json") ? values : english;
    expect(Object.keys(catalog).sort(), file).toEqual(Object.keys(reference).sort());
    for (const [key, text] of Object.entries(catalog)) {
      expect(text.trim(), key).not.toBe("");
      expect(parameters(text), key).toEqual(parameters(reference[key]));
    }
  }
});
