import { describe, expect, it } from "vitest";
import { presetRange, validRange } from "./usage-dates";

describe("usage date ranges", () => {
  it("uses UTC dates and includes today in seven and thirty day windows", () => {
    const now = new Date("2024-03-01T00:10:00Z");
    expect(presetRange("7", now)).toEqual({ from: "2024-02-24", to: "2024-03-01" });
    expect(presetRange("30", now)).toEqual({ from: "2024-02-01", to: "2024-03-01" });
    expect(presetRange("month", now)).toEqual({ from: "2024-03-01", to: "2024-03-01" });
    expect(presetRange("all", now)).toEqual({ from: "", to: "" });
  });
  it("validates real dates, order and a maximum of 366 included days", () => {
    expect(validRange("2024-01-01", "2024-12-31")).toBe(true);
    expect(validRange("2024-02-29", "2024-02-29")).toBe(true);
    expect(validRange("2023-02-29", "2023-03-01")).toBe(false);
    expect(validRange("2024-01-01", "2025-01-01")).toBe(false);
    expect(validRange("2024-03-02", "2024-03-01")).toBe(false);
  });
});
