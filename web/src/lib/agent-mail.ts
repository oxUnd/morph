export interface AgentMailItem {
  kind: "agent_message";
  id: string;
  turnId: string;
  text: string;
  body: string;
  sender: string | null;
  recipient: string | null;
  messageType: string;
}

// Only call this for runtime mail events or history marked source=agent_mail.
// The transport can deliver several envelopes in one acknowledged batch.
export function agentMailItems(content: string, turnId: string, id: string): AgentMailItem[] {
  const text = content.replace(/\r\n/g, "\n");
  const headers = [
    ...text.matchAll(
      /(?:^|\n\n)Message Type: ([A-Z_]+)\nSender: ([^\n]+)\nRecipient: ([^\n]+)\nPayload:\n/g,
    ),
  ];
  if (!headers.length || headers[0]?.index !== 0) {
    return [
      {
        kind: "agent_message",
        id,
        turnId,
        text,
        body: text,
        sender: null,
        recipient: null,
        messageType: "MESSAGE",
      },
    ];
  }
  return headers.map((header, index) => {
    const start = header.index + (header[0].startsWith("\n\n") ? 2 : 0);
    const next = headers[index + 1];
    const end = next ? next.index + 2 : text.length;
    return {
      kind: "agent_message",
      id: `${id}-${index}`,
      turnId,
      text: text.slice(start, end),
      body: text.slice(header.index + header[0].length, end).trimEnd(),
      sender: header[2] ?? null,
      recipient: header[3] ?? null,
      messageType: header[1] ?? "MESSAGE",
    };
  });
}
