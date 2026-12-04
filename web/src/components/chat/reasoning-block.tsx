import { CodeBlock } from "@/components/ui/code-block";

export function ReasoningBlock({
  text,
  source,
  streaming,
}: {
  text: string;
  source: "thought" | "reasoning";
  streaming: boolean;
}) {
  return (
    <div>
      {streaming && (
        <p className="mb-1 line-clamp-2 whitespace-pre-wrap text-xs leading-6 text-muted-foreground">
          {text.slice(-400)}
        </p>
      )}
      <details className="min-w-0 py-2 text-xs text-muted-foreground">
        <summary className="cursor-pointer rounded py-1">
          {source === "thought" ? "Model activity" : "Reasoning"}
          {streaming ? " · receiving" : ""}
        </summary>
        <CodeBlock label={source === "thought" ? "Model activity" : "Reasoning"} value={text} />
      </details>
    </div>
  );
}
