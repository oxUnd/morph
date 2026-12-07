import { describe, expect, it } from "vitest";
import { messageWithQuote, quotedMessage } from "./quoted-reply";

describe("quoted input", () => {
  it("preserves full multiline quotations and the follow-up separately", () => {
    const quote = {
      id: "reply",
      text: "First paragraph\n\n> A nested quote\n\n![Image](morph-file://output/a.png)",
    };
    expect(quotedMessage(messageWithQuote("Change the size", quote))).toEqual({
      quote: quote.text,
      text: "Change the size",
    });
    expect(quotedMessage(messageWithQuote("", quote))).toEqual({ quote: quote.text, text: "" });
  });
  it("leaves ordinary user text and malformed markers unchanged", () => {
    for (const text of [
      "Ordinary text\n> A quote",
      "Quoted Morph response:\nNot a quote",
      "Quoted Morph response:\n> Quoted\nNo separator",
    ]) {
      expect(quotedMessage(text)).toEqual({ text, quote: null });
    }
  });
});
