export interface QuotedReply {
  id: string;
  text: string;
}

export function messageWithQuote(text: string, quote: QuotedReply | null): string {
  if (!quote) return text;
  return `Quoted Morph response:\n${quote.text.replace(/^/gm, "> ")}\n\n${text.trim()}`.trim();
}

export function quotedMessage(text: string): { text: string; quote: string | null } {
  const prefix = "Quoted Morph response:\n";
  const unchanged = { text, quote: null };
  if (!text.startsWith(prefix)) return unchanged;
  const lines = text.slice(prefix.length).split("\n");
  let end = 0;
  while (lines[end]?.startsWith("> ") || lines[end] === ">") end++;
  if (!end || (end < lines.length && lines[end] !== "")) return unchanged;
  return {
    quote: lines
      .slice(0, end)
      .map((line) => line.slice(2))
      .join("\n"),
    text: lines.slice(end + 1).join("\n"),
  };
}
