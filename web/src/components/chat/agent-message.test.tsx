import { fireEvent, render, screen } from "@testing-library/react";
import { expect, it } from "vitest";
import { agentMailItems } from "@/lib/agent-mail";
import { AgentMessage } from "./agent-message";

it("labels agent reports by their sender and expands readable content instead of a You message", () => {
  const original =
    "Message Type: FINAL_ANSWER\nSender: /root/gamma-data\nRecipient: /root\nPayload:\n**Verified** the data.\n\n";
  const item = agentMailItems(original, "turn", "mail")[0];
  if (!item) throw new Error("Missing test message");
  const view = render(<AgentMessage item={item} />);
  expect(screen.getByText("gamma-data")).toBeTruthy();
  expect(screen.getByText("Final report")).toBeTruthy();
  expect(screen.queryByText("You")).toBeNull();
  const summary = view.container.querySelector("summary");
  if (!summary) throw new Error("Missing message disclosure");
  fireEvent.click(summary);
  expect(screen.getByText("Verified").tagName).toBe("STRONG");
  expect(screen.getByText("From /root/gamma-data · To /root")).toBeTruthy();
  expect(screen.getByText("Original message", { selector: "summary" })).toBeTruthy();
});
