import { cleanup, fireEvent, render, screen, within } from "@testing-library/react";
import { afterEach, expect, it, vi } from "vitest";
import type { PlanState } from "@/lib/plan-state";
import { PlanPanel } from "./plan-panel";

const plan: PlanState = {
  selectedPlanId: "first",
  plans: [
    {
      id: "first",
      name: "Build",
      goal: "Check the implementation",
      steps: [
        { id: 1, description: "Inspect", status: "completed" },
        { id: 2, description: "Implement", status: "in_progress" },
        { id: 3, description: "Verify", status: "pending" },
      ],
    },
  ],
};
afterEach(cleanup);

it("shows a read-only checklist with completed ticks and the current task", () => {
  render(<PlanPanel state={plan} />);
  expect(screen.getByRole("button", { name: "Plan: 1 of 3 tasks completed" })).toBeTruthy();
  const tasks = within(screen.getByRole("list", { name: "Plan tasks" })).getAllByRole("listitem");
  expect(tasks[0]?.textContent).toBe("Completed: Inspect");
  expect(tasks[1]?.getAttribute("aria-current")).toBe("step");
  expect(tasks[2]?.textContent).toBe("Pending: Verify");
  expect(screen.queryByRole("checkbox")).toBeNull();
});

it("keeps the panel collapsed as tasks complete and announces real progress", () => {
  const view = render(<PlanPanel state={plan} />);
  fireEvent.click(screen.getByRole("button", { name: /Plan:/ }));
  view.rerender(
    <PlanPanel
      state={{
        ...plan,
        plans: plan.plans.map((entry) => ({
          ...entry,
          steps: entry.steps.map((step) => ({ ...step, status: "completed" })),
        })),
      }}
    />,
  );
  expect(
    screen
      .getByRole("button", { name: "Plan: 3 of 3 tasks completed" })
      .getAttribute("aria-expanded"),
  ).toBe("false");
  expect(screen.getByRole("status").textContent).toContain("3 of 3 tasks completed");
  expect(screen.queryByRole("list", { name: "Plan tasks" })).toBeNull();
});

it("switches between plans without counting failed or skipped tasks as completed", () => {
  render(
    <PlanPanel
      state={{
        ...plan,
        plans: [
          ...plan.plans,
          {
            id: "other",
            name: "Review",
            goal: "Review follow-up",
            steps: [
              { id: 1, description: "Missing backend", status: "failed" },
              { id: 2, description: "Optional check", status: "skipped" },
            ],
          },
        ],
      }}
    />,
  );
  fireEvent.change(screen.getByRole("combobox", { name: "Choose plan" }), {
    target: { value: "other" },
  });
  expect(screen.getByRole("button", { name: "Plan: 0 of 2 tasks completed" })).toBeTruthy();
  expect(screen.getByText("Review follow-up")).toBeTruthy();
  expect(screen.queryByText("Inspect")).toBeNull();
});

it("does not display an empty plan region", () => {
  const view = render(<PlanPanel state={null} />);
  expect(screen.queryByRole("complementary", { name: "Session plan" })).toBeNull();
  view.rerender(<PlanPanel state={{ plans: [] }} />);
  expect(screen.queryByRole("complementary", { name: "Session plan" })).toBeNull();
});

it("temporarily compacts the plan for another open dock without losing its expansion preference", () => {
  const inspect = vi.fn();
  const view = render(<PlanPanel state={plan} onInspect={inspect} />);
  view.rerender(<PlanPanel state={plan} collapsed onInspect={inspect} />);
  expect(screen.queryByRole("list", { name: "Plan tasks" })).toBeNull();
  fireEvent.click(screen.getByRole("button", { name: "Plan: 1 of 3 tasks completed" }));
  expect(inspect).toHaveBeenCalledOnce();
  view.rerender(<PlanPanel state={plan} onInspect={inspect} />);
  expect(screen.getByRole("list", { name: "Plan tasks" })).toBeTruthy();
});

it("preserves the user's expanded checklist through completion and a later reopened task", () => {
  const view = render(<PlanPanel state={plan} />);
  const details = screen.getByRole("list", { name: "Plan tasks" });
  view.rerender(
    <PlanPanel
      state={{
        ...plan,
        plans: plan.plans.map((entry) => ({
          ...entry,
          steps: entry.steps.map((step) => ({ ...step, status: "completed" })),
        })),
      }}
    />,
  );
  const toggle = screen.getByRole("button", { name: "Plan: 3 of 3 tasks completed" });
  expect(toggle.getAttribute("aria-expanded")).toBe("true");
  expect(screen.getByRole("list", { name: "Plan tasks" })).toBe(details);
  fireEvent.click(toggle);
  view.rerender(<PlanPanel state={plan} />);
  expect(toggle.getAttribute("aria-expanded")).toBe("false");
  expect(screen.queryByRole("list", { name: "Plan tasks" })).toBeNull();
});
