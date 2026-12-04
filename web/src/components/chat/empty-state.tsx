import { ArrowUpRight } from "lucide-react";

const suggestions = [
  "Inspect the repository and explain its architecture.",
  "Review the current changes for bugs and missing tests.",
  "Help me plan and implement a new feature.",
];
export function EmptyState({ onPick }: { onPick: (prompt: string) => void }) {
  return (
    <div className="my-auto max-w-xl py-14 sm:py-24">
      <h2 className="text-2xl font-medium tracking-[-0.02em]">What are we working on?</h2>
      <p className="mt-3 text-sm leading-6 text-muted-foreground">
        Start a task here. Follow its progress in the conversation, or open another session while it
        runs.
      </p>
      <div className="mt-8 space-y-1">
        {suggestions.map((prompt) => (
          <button
            type="button"
            key={prompt}
            className="flex w-full items-center justify-between gap-3 rounded px-2 py-2.5 text-left text-sm text-muted-foreground hover:bg-muted hover:text-foreground focus-visible:outline-2 focus-visible:outline-ring"
            onClick={() => onPick(prompt)}
          >
            {prompt}
            <ArrowUpRight className="size-4 shrink-0" />
          </button>
        ))}
      </div>
    </div>
  );
}
