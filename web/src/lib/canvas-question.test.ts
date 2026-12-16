import { expect, it } from "vitest";
import { questionText } from "./canvas-question";
import { mergeTranscript } from "./transcript";

it("merges a saved Canvas request with the live row without duplicating the prompt", () => {
  const questions = [
    {
      node_id: "cover",
      modality: "image" as const,
      target: true,
      again: false,
      prompt: "Design SHIFT",
      settings: { count: 3 },
      references: [],
    },
  ];
  const items = mergeTranscript(
    [
      {
        id: 1,
        role: "user",
        turn_id: "turn",
        content: "Canvas request:\nimage: Design SHIFT\n",
        token_count: 0,
        compressed: 0,
        created_at: 0,
        canvas_questions: questions,
      },
    ],
    [{ kind: "user", id: "live", text: questionText(questions, ""), turnId: "turn", questions }],
  );
  expect(items).toHaveLength(1);
  expect(items[0]).toMatchObject({
    id: "live",
    questions,
    text: "Design SHIFT",
    delivery: "delivered",
  });
});
