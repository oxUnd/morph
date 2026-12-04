import { describe, expect, it } from "vitest";
import { agentMailItems } from "./agent-mail";
import { createInitialStreamState, streamReducer } from "./stream-reducer";
import { historyItems, mergeTranscript } from "./transcript";

const mail =
  "Message Type: FINAL_ANSWER\nSender: /root/gamma-data\nRecipient: /root\nPayload:\n**Verified** the data.\n\n";
function history(source: string) {
  return [
    {
      id: 1,
      role: "user",
      content: mail,
      turn_id: "turn",
      payload_json: JSON.stringify({ source }),
      token_count: 0,
      compressed: 0,
      created_at: 0,
    },
  ];
}

describe("agent message presentation", () => {
  it("splits mailbox batches and keeps the sender, kind, body and original transport", () => {
    const messages = agentMailItems(
      mail + mail.replace("gamma-data", "alpha-brief"),
      "turn",
      "batch",
    );
    expect(messages).toHaveLength(2);
    expect(messages[0]).toMatchObject({
      kind: "agent_message",
      sender: "/root/gamma-data",
      recipient: "/root",
      messageType: "FINAL_ANSWER",
      body: "**Verified** the data.",
      text: mail,
    });
    expect(messages[1]?.sender).toBe("/root/alpha-brief");
    expect(messages[0]?.id).not.toBe(messages[1]?.id);
  });
  it("classifies history by source metadata, never by the model-facing user role alone", () => {
    expect(historyItems(history("agent_mail"))[0]?.kind).toBe("agent_message");
    expect(historyItems(history("user"))[0]?.kind).toBe("user");
  });
  it("renders a trusted but unfamiliar mailbox payload without losing its content", () => {
    expect(agentMailItems("Unstructured receipt", "turn", "mail")[0]).toMatchObject({
      kind: "agent_message",
      body: "Unstructured receipt",
      sender: null,
    });
  });
  it("uses the same category for live runtime mail and recovered history without duplicates", () => {
    const live = streamReducer(createInitialStreamState(), {
      type: "event",
      eventId: 1,
      event: {
        id: 1,
        type: "runtime_event",
        data: {
          turn_id: "turn",
          agent_id: "/root",
          event: { name: "react.agent.mail", data: { text: mail } },
        },
      },
    });
    expect(live.items[0]?.kind).toBe("agent_message");
    expect(live.items.some((item) => item.kind === "user")).toBe(false);
    const merged = mergeTranscript(history("agent_mail"), live.items);
    expect(merged).toHaveLength(1);
    expect(merged[0]?.kind).toBe("agent_message");
    const restored = streamReducer(createInitialStreamState(), {
      type: "event",
      eventId: 2,
      event: {
        id: 2,
        type: "snapshot",
        data: { turn_id: "turn", status: "completed", history: { items: history("agent_mail") } },
      },
    });
    expect(restored.items[0]?.kind).toBe("agent_message");
    expect(restored.items.some((item) => item.kind === "user")).toBe(false);
  });
});
