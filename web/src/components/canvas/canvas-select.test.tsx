import { render, screen } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { useState } from "react";
import { describe, expect, it, vi } from "vitest";
import { CanvasSelect } from "./canvas-select";

const options = [
  { value: "", label: "Default model" },
  { value: "disabled", label: "Unavailable", disabled: true },
  { value: "quality", label: "Quality" },
  { value: "fast", label: "Fast" },
];

function Example({
  onChange = vi.fn(),
  portalContainer,
}: {
  onChange?: (value: string) => void;
  portalContainer?: HTMLElement | null;
}) {
  const [value, setValue] = useState("");
  return (
    <CanvasSelect
      aria-label="Model"
      value={value}
      options={options}
      onValueChange={(next) => {
        setValue(next);
        onChange(next);
      }}
      portalContainer={portalContainer}
    />
  );
}

function ModalExample({ onChange }: { onChange: (value: string) => void }) {
  const [dialog, setDialog] = useState<HTMLDialogElement | null>(null);
  return (
    <dialog open ref={setDialog} aria-label="Image edit">
      <Example onChange={onChange} portalContainer={dialog} />
    </dialog>
  );
}

describe("anchored canvas select", () => {
  it("keeps a modal menu inside its native dialog for pointer and keyboard selection", async () => {
    const change = vi.fn();
    render(<ModalExample onChange={change} />);
    const dialog = screen.getByRole("dialog", { name: "Image edit" });
    const trigger = screen.getByRole("combobox", { name: "Model" });
    await userEvent.click(trigger);
    expect(screen.getByRole("listbox").closest("dialog")).toBe(dialog);
    await userEvent.click(screen.getByRole("option", { name: "Quality" }));
    expect(change).toHaveBeenLastCalledWith("quality");
    expect(document.activeElement).toBe(trigger);
    await userEvent.keyboard("{Enter}");
    expect(screen.getByRole("listbox").closest("dialog")).toBe(dialog);
    await userEvent.keyboard("f{Enter}");
    expect(change).toHaveBeenLastCalledWith("fast");
    expect(document.activeElement).toBe(trigger);
  });

  it("opens below the trigger and preserves the empty default value", async () => {
    const change = vi.fn();
    render(<Example onChange={change} />);
    await userEvent.click(screen.getByRole("combobox", { name: "Model" }));
    expect(screen.getByRole("listbox").dataset.side).toBe("bottom");
    await userEvent.click(screen.getByRole("option", { name: "Quality" }));
    expect(change).toHaveBeenLastCalledWith("quality");
    expect(screen.queryByRole("listbox")).toBeNull();
    await userEvent.click(screen.getByRole("combobox", { name: "Model" }));
    await userEvent.click(screen.getByRole("option", { name: "Default model" }));
    expect(change).toHaveBeenLastCalledWith("");
  });

  it("supports keyboard selection while skipping disabled options and restores focus", async () => {
    const change = vi.fn();
    render(<Example onChange={change} />);
    const trigger = screen.getByRole("combobox", { name: "Model" });
    trigger.focus();
    await userEvent.keyboard("{ArrowDown}");
    await screen.findByRole("listbox");
    await userEvent.keyboard("{ArrowDown}{Enter}");
    expect(change).toHaveBeenLastCalledWith("quality");
    expect(document.activeElement).toBe(trigger);
    await userEvent.keyboard("{Enter}");
    await screen.findByRole("listbox");
    await userEvent.keyboard("f{Enter}");
    expect(change).toHaveBeenLastCalledWith("fast");
  });

  it("cancels with Escape without selecting or submitting the creation form", async () => {
    const submit = vi.fn((event) => event.preventDefault());
    const change = vi.fn();
    render(
      <form onSubmit={submit}>
        <Example onChange={change} />
      </form>,
    );
    const trigger = screen.getByRole("combobox", { name: "Model" });
    await userEvent.click(trigger);
    await userEvent.keyboard("{End}{Escape}");
    expect(screen.queryByRole("listbox")).toBeNull();
    expect(change).not.toHaveBeenCalled();
    expect(submit).not.toHaveBeenCalled();
    expect(document.activeElement).toBe(trigger);
  });
});
