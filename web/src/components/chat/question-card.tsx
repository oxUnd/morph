import { Check, Clock3, Loader2, MessageCircleQuestion, Send, Sparkles } from "lucide-react";
import { useEffect, useMemo, useState } from "react";
import { Markdown } from "@/components/markdown";
import { Badge } from "@/components/ui/badge";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { Notice } from "@/components/ui/notice";
import { useMessages } from "@/i18n";
import { errorMessage } from "@/lib/api";
import {
  type ActionRequest,
  buildAskUserAction,
  toggleChoice,
  validateAskUser,
} from "@/lib/interactions";
import type { PendingInteraction } from "@/lib/stream-reducer";
import { cn } from "@/lib/utils";
import { InteractionCard } from "./interaction-card";

type AskInteraction = Extract<PendingInteraction, { kind: "ask_user" }>;

function countdownLabel(seconds: number): string {
  const minutes = Math.floor(seconds / 60);
  const rest = seconds % 60;
  return `${minutes}:${rest.toString().padStart(2, "0")}`;
}

export function AskUserCard({
  interaction,
  busy,
  onSubmit,
}: {
  interaction: AskInteraction;
  busy: boolean;
  onSubmit: (action: ActionRequest) => Promise<void>;
}) {
  const t = useMessages();

  const data = interaction.data;
  const [selected, setSelected] = useState<string[]>([]);
  const [custom, setCustom] = useState("");
  const [error, setError] = useState<string | null>(null);
  const [now, setNow] = useState(() => Date.now());

  const timeoutSeconds = data.timeout_seconds ?? 0;
  const deadline = timeoutSeconds > 0 ? interaction.receivedAt + timeoutSeconds * 1000 : 0;
  const remaining = deadline > 0 ? Math.max(0, Math.ceil((deadline - now) / 1000)) : null;
  const expired = remaining !== null && remaining <= 0;
  const validation = useMemo(
    () => validateAskUser(data, selected, custom),
    [custom, data, selected],
  );

  useEffect(() => {
    if (!deadline) return;
    const interval = window.setInterval(() => setNow(Date.now()), 1000);
    return () => window.clearInterval(interval);
  }, [deadline]);

  async function submit(answers?: string[]) {
    if (busy || expired) return;
    if (!answers && !validation.valid) {
      setError(validation.reason);
      return;
    }
    setError(null);
    try {
      await onSubmit(
        answers
          ? { type: "answer", payload: { request_id: data.request_id, answers } }
          : buildAskUserAction(data, selected, custom),
      );
    } catch (submitError) {
      setError(errorMessage(submitError));
    }
  }

  const multiselect = data.selection_mode === "multi";
  const recommended = new Set(data.recommended_indices ?? []);
  const min = Number.isFinite(data.min_choices) ? data.min_choices : 0;
  const max = Number.isFinite(data.max_choices) ? data.max_choices : 0;

  return (
    <InteractionCard
      tone="primary"
      icon={MessageCircleQuestion}
      label={t("chat.inputRequested")}
      badges={
        <>
          <Badge variant={data.response_policy === "optional" ? "outline" : "warning"}>
            {data.response_policy === "optional" ? t("common.optional") : t("common.required")}
          </Badge>
          {multiselect && <Badge variant="secondary">{t("common.multiSelect")}</Badge>}
        </>
      }
      prompt={<Markdown content={data.question || t("chat.theAgentNeedsYourInput")} />}
      status={
        remaining !== null &&
        !expired && (
          <span
            className={cn(
              "inline-flex items-center gap-1 text-caption tabular-nums",
              remaining <= 10 ? "text-destructive" : "text-muted-foreground",
            )}
          >
            <Clock3 className="size-3" />
            {countdownLabel(remaining)} left
          </span>
        )
      }
      actions={
        <>
          {min === 0 && (
            <Button
              disabled={busy || expired}
              size="sm"
              type="button"
              variant="ghost"
              onClick={() => void submit([])}
            >
              {t("common.skip")}
            </Button>
          )}
          <Button
            disabled={busy || expired || !validation.valid}
            size="sm"
            type="button"
            onClick={() => void submit()}
          >
            {busy ? <Loader2 className="animate-spin" /> : <Send />}
            {t("common.sendAnswer")}
          </Button>
        </>
      }
    >
      {data.choices.length > 0 && (
        <fieldset
          className={cn(
            "mt-4 grid gap-2",
            data.choices.length > 3 ? "sm:grid-cols-2" : "grid-cols-1",
          )}
          aria-label={t("chat.answerChoices")}
        >
          {data.choices.map((choice, index) => {
            const active = selected.includes(choice);
            const atLimit = multiselect && max > 0 && selected.length >= max && !active;
            return (
              <button
                key={choice}
                aria-pressed={active}
                className={cn(
                  "group flex min-h-11 w-full items-start gap-2.5 rounded-xl border px-3 py-2.5 text-left text-sm outline-none transition-[border-color,background-color,box-shadow] focus-visible:ring-2 focus-visible:ring-ring",
                  active
                    ? "border-primary bg-accent"
                    : "border-input bg-input-background hover:border-primary hover:bg-accent",
                  atLimit && "cursor-not-allowed opacity-55",
                )}
                disabled={busy || expired || atLimit}
                type="button"
                onClick={() => {
                  setSelected((current) => toggleChoice(data, current, choice));
                  setError(null);
                }}
              >
                <span
                  className={cn(
                    "mt-0.5 flex size-4 shrink-0 items-center justify-center border transition-colors",
                    multiselect ? "rounded-[4px]" : "rounded-full",
                    active
                      ? "border-primary bg-primary text-primary-foreground"
                      : "border-input bg-input-background",
                  )}
                >
                  {active && <Check className="size-3" strokeWidth={3} />}
                </span>
                <Markdown
                  className="choice-markdown min-w-0 flex-1"
                  content={choice}
                  interactive={false}
                />
                {recommended.has(index) && (
                  <Badge className="mt-0.5 shrink-0" variant="success">
                    <Sparkles className="size-2.5" />
                    {t("common.recommended")}
                  </Badge>
                )}
              </button>
            );
          })}
        </fieldset>
      )}

      <div className="mt-4">
        <Input
          aria-label={t("common.customAnswer")}
          disabled={busy || expired}
          placeholder={multiselect ? t("chat.addYourOwnAnswer") : t("chat.orTypeACustomAnswer")}
          value={custom}
          onChange={(event) => {
            setCustom(event.target.value);
            setError(null);
          }}
          onKeyDown={(event) => {
            if (event.key === "Enter" && !event.nativeEvent.isComposing) {
              event.preventDefault();
              void submit();
            }
          }}
        />
        <div className="mt-1.5 text-caption leading-4 text-muted-foreground">
          {custom.trim()
            ? multiselect
              ? t("chat.yourTextIsAddedToTheSelectedAnswers")
              : t("chat.yourTextReplacesTheSelectedChoiceForA")
            : min > 0 || max > 0
              ? t("chat.selection", {
                  limits:
                    (min > 1 ? t("chat.atLeast", { 0: min }) : t("common.choose")) +
                    (max > 0 ? t("chat.upTo", { max }) : ""),
                  count: selected.length,
                })
              : t("chat.optionalPromptYouCanSkipIt")}
        </div>
      </div>

      {(error || validation.reason) && !expired && (
        <Notice className="mt-3">{error ?? validation.reason}</Notice>
      )}
      {expired && (
        <Notice tone="warning" className="mt-3">
          {t("chat.thisPromptTimedOutTheAgentIsContinuing")}
        </Notice>
      )}
    </InteractionCard>
  );
}
