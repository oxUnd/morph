import { describe, expect, it } from "vitest";
import { fileMention, fileMentionQuery, fileMentions } from "./file-mentions";

describe("file mentions", () => {
  it("round trips same-name files, escaped labels, unicode and URL punctuation", () => {
    const references = [
      { root: "workspace" as const, path: "uploads/图 [1] (#a).png" },
      { root: "output" as const, path: "图 [1] (#a).png" },
    ];
    const text = references.map((file) => fileMention("图 [1] (#a).png", file)).join(" and ");
    expect(fileMentions(text).map(({ reference }) => reference)).toEqual(references);
    expect(fileMentions(text).map(({ name }) => name)).toEqual([
      "图 [1] (#a).png",
      "图 [1] (#a).png",
    ]);
  });

  it("opens at a word boundary, supports spaces, and ignores email addresses and unrelated links", () => {
    expect(fileMentionQuery("参考 @my image", 12)).toMatchObject({ query: "my image", start: 3 });
    expect(fileMentionQuery("person@example.com", 18)).toBeNull();
    expect(
      fileMentions("[@bad](https://example.com) [@bad](morph-file://private/etc) @plain"),
    ).toEqual([]);
    expect(fileMentionQuery("@first\nnext", 11)).toBeNull();
  });
});
