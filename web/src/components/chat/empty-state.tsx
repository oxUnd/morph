import { ArrowUpRight } from "lucide-react";
import { useMessages } from "@/i18n";

export function EmptyState({ onPick }: { onPick: (prompt: string) => void }) {
  const t = useMessages();
  const suggestions = [
    t("chat.inspectTheRepositoryAndExplainItsArchitecture"),
    t("chat.reviewTheCurrentChangesForBugsAndMissing"),
    t("chat.helpMePlanAndImplementANewFeature"),
  ];

  return (
    <div className="my-auto max-w-xl py-14 sm:py-24">
      <h2 className="text-2xl font-medium tracking-[-0.02em]">{t("chat.whatAreWeWorkingOn")}</h2>
      <p className="mt-3 text-sm leading-6 text-muted-foreground">
        {t("chat.startATaskHereFollowItsProgressIn")}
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
