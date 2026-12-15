import { render, screen } from "@testing-library/react";
import { Check } from "lucide-react";
import { describe, expect, it, vi } from "vitest";
import { cn } from "@/lib/utils";
import { Button } from "./button";
import { CloseButton } from "./close-button";
import { Input } from "./input";
import { NativeSelect } from "./native-select";
import { PanelHeader, PanelTitle } from "./panel-header";
import { PanelToggle } from "./panel-toggle";
import { Textarea } from "./textarea";

describe("shared Web controls", () => {
  it.each(["caption", "detail", "reading", "brand", "page", "display"])(
    "merges the %s size separately from the foreground color",
    (role) => {
      expect(cn("text-sm text-primary", `text-${role}`, "text-muted-foreground")).toBe(
        `text-${role} text-muted-foreground`,
      );
    },
  );

  it("keeps equally dense fields aligned with consistent focus, error and disabled states", () => {
    const { container } = render(
      <>
        <Input density="compact" aria-label="Amount" />
        <NativeSelect density="compact" aria-label="Mode" />
        <Textarea aria-label="Description" />
      </>,
    );
    const fields = Array.from(container.querySelectorAll("input,select,textarea"));
    expect(fields).toHaveLength(3);
    for (const field of fields) {
      for (const value of [
        "border-input",
        "focus-visible:-outline-offset-1",
        "aria-invalid:border-destructive",
        "disabled:bg-muted",
      ])
        expect(field.classList.contains(value)).toBe(true);
      if (field.tagName !== "TEXTAREA") expect(field.className).toMatch(/\bh-8\b.*text-xs/);
    }
  });

  it("keeps panel actions accessible at icon-only widths without submitting a form", () => {
    const submit = vi.fn();
    const toggle = vi.fn();
    render(
      <form onSubmit={submit}>
        <PanelHeader>
          <PanelTitle>Tools</PanelTitle>
          <PanelToggle icon={Check} label="Jobs" count={3} open onClick={toggle} />
          <CloseButton aria-label="Close tools" />
        </PanelHeader>
      </form>,
    );
    const jobs = screen.getByRole("button", { name: "Jobs" });
    expect(jobs.getAttribute("aria-expanded")).toBe("true");
    expect(jobs.textContent).toContain("3");
    jobs.click();
    screen.getByRole("button", { name: "Close tools" }).click();
    expect(toggle).toHaveBeenCalledOnce();
    expect(submit).not.toHaveBeenCalled();
  });

  it("keeps icon and text button sizes paired", () => {
    const { container } = render(
      <>
        <Button size="xs">Add</Button>
        <Button size="icon-xs" aria-label="Check">
          <Check />
        </Button>
        <Button size="sm">Save</Button>
        <Button size="icon-sm" aria-label="Done">
          <Check />
        </Button>
        <Button variant="destructive">Delete</Button>
      </>,
    );
    const buttons = container.querySelectorAll("button");
    for (const [i, size, icon] of [
      [0, "6", "3"],
      [2, "8", "3.5"],
    ] as const) {
      expect(buttons[i].classList.contains(`h-${size}`)).toBe(true);
      expect(buttons[i + 1].classList.contains(`size-${size}`)).toBe(true);
      for (const button of [buttons[i], buttons[i + 1]])
        expect(button.classList.contains(`[&_svg]:size-${icon}`)).toBe(true);
    }
    expect(buttons[4].classList.contains("text-destructive-foreground")).toBe(true);
  });
});
