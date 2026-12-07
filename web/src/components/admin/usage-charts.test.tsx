import { fireEvent, render, screen } from "@testing-library/react";
import { describe, expect, it, vi } from "vitest";
import { DailyUsageChart, UsageHeatmap } from "./usage-charts";

const days = [
  { date: "2024-02-28", usage: { input_tokens: "10", output_tokens: "2", total_tokens: "12" } },
  {
    date: "2024-02-29",
    usage: {
      input_tokens: "9007199254740993",
      output_tokens: "17",
      total_tokens: "9007199254741010",
    },
  },
];

describe("usage charts", () => {
  it("allows exact daily counts to be inspected with the keyboard slider", () => {
    render(<DailyUsageChart days={days} partial={false} />);
    const slider = screen.getByRole("slider", { name: "Inspect daily token usage" });
    expect(slider.getAttribute("aria-valuetext")).toContain(
      BigInt(days[1]?.usage.total_tokens ?? "0").toLocaleString(),
    );
    fireEvent.change(slider, { target: { value: "0" } });
    expect(slider.getAttribute("aria-valuetext")).toBe("2024-02-28: 12 tokens");
    expect(screen.getByText("10 input")).toBeTruthy();
  });
  it("shows daily heatmap counts and lets mouse/keyboard users select a date", () => {
    const select = vi.fn(),
      year = vi.fn();
    render(
      <UsageHeatmap
        days={days}
        year={2024}
        partial={false}
        selectedDate="2024-02-28"
        onYearChange={year}
        onSelectDay={select}
      />,
    );
    const first = screen.getByRole("button", { name: "2024-02-28: 12 tokens" });
    const last = screen.getByRole("button", {
      name: `2024-02-29: ${BigInt(days[1]?.usage.total_tokens ?? "0").toLocaleString()} tokens`,
    });
    expect(first.getAttribute("aria-pressed")).toBe("true");
    fireEvent.pointerEnter(first);
    expect(screen.getByText("2024-02-28 · 12 tokens · UTC")).toBeTruthy();
    fireEvent.keyDown(first, { key: "ArrowDown" });
    expect(document.activeElement).toBe(last);
    fireEvent.click(last);
    expect(select).toHaveBeenCalledWith("2024-02-29");
    fireEvent.change(screen.getByRole("combobox", { name: "Activity year" }), {
      target: { value: "2023" },
    });
    expect(year).toHaveBeenCalledWith(2023);
  });
});
