import { fireEvent, render, screen } from "@testing-library/react";
import { describe, expect, it, vi } from "vitest";
import { emptyCanvas } from "@/lib/canvas";
import { CanvasNavigator } from "./canvas-navigator";

describe("canvas card navigation", () => {
  it("finds identical titles by ID/content and reveals the exact chosen card", () => {
    const reveal = vi.fn();
    render(
      <CanvasNavigator
        document={{
          ...emptyCanvas(),
          items: [
            {
              id: "first",
              kind: "note",
              title: "Scene",
              text: "Forest",
              x: 0,
              y: 0,
              width: 280,
              height: 220,
            },
            {
              id: "second",
              kind: "note",
              title: "Scene",
              text: "Ocean",
              x: 500,
              y: 0,
              width: 280,
              height: 220,
            },
          ],
        }}
        selected={[]}
        focused={false}
        onFocus={vi.fn()}
        onReveal={reveal}
      />,
    );
    expect(screen.getByRole("button", { name: "Focus selected branch" })).toHaveProperty(
      "disabled",
      true,
    );
    fireEvent.click(screen.getByRole("button", { name: "Find canvas card" }));
    fireEvent.change(screen.getByRole("textbox", { name: "Search canvas cards" }), {
      target: { value: "ocean" },
    });
    expect(screen.queryByRole("button", { name: "Go to Scene (first)" })).toBeNull();
    fireEvent.click(screen.getByRole("button", { name: "Go to Scene (second)" }));
    expect(reveal).toHaveBeenCalledWith("second");
    expect(screen.queryByRole("dialog", { name: "Find canvas card" })).toBeNull();
  });
});
