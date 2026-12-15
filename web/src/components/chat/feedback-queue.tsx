import * as Collapsible from "@radix-ui/react-collapsible";
import { ChevronDown, Clock3, Loader2, TriangleAlert } from "lucide-react";
import { useLayoutEffect, useRef, useState } from "react";
import { quantity, useMessages } from "@/i18n";
import type { StreamItem } from "@/lib/stream-reducer";
import { cn } from "@/lib/utils";
import { UserMessageBody } from "./chat-message";

type Feedback = Extract<StreamItem, { kind: "user" }>;

export function FeedbackQueue({ items, sessionId }: { items: Feedback[]; sessionId: string }) {
  const t = useMessages();
  const [open, setOpen] = useState(true);
  const list = useRef<HTMLOListElement>(null);
  const latest = items.at(-1)?.id;
  const unconfirmed = items.filter((item) => item.delivery === "unconfirmed").length;
  const sending = items.some((item) => item.delivery === "sending");
  const mixed = items.some((item) => item.delivery !== items[0].delivery);
  const Icon = unconfirmed ? TriangleAlert : sending ? Loader2 : Clock3;

  useLayoutEffect(() => {
    const node = list.current;
    if (open && latest && node) node.scrollTop = node.scrollHeight;
  }, [open, latest]);

  return (
    <section aria-label={t("chat.pendingFeedback")} className="mb-3 min-w-0">
      <Collapsible.Root open={open} onOpenChange={setOpen}>
        <Collapsible.Content>
          <ol
            ref={list}
            className="flex max-h-[min(24dvh,13rem)] flex-col items-end gap-2 overflow-y-auto overscroll-contain py-1"
          >
            {items.map((item) => (
              <li
                key={item.id}
                className={cn(
                  "min-w-0 max-w-[90%] shrink-0 rounded-2xl rounded-br-sm px-4 py-2 @min-[560px]/chat:max-w-[75%]",
                  item.delivery === "unconfirmed" ? "bg-warning/10" : "bg-primary/10",
                )}
              >
                <UserMessageBody compact content={item.text} sessionId={sessionId} />
                {mixed && (
                  <span className="mt-1 block text-right text-caption text-muted-foreground">
                    {item.delivery === "unconfirmed"
                      ? t("chat.turnEndedDeliveryUnconfirmed")
                      : item.delivery === "sending"
                        ? t("common.sending")
                        : t("chat.queuedForThisTurn")}
                  </span>
                )}
              </li>
            ))}
          </ol>
        </Collapsible.Content>
        <Collapsible.Trigger
          className={cn(
            "group ml-auto flex min-h-8 max-w-full items-center gap-1.5 rounded-md py-1 text-right text-xs font-medium hover:underline",
            unconfirmed ? "text-warning" : "text-primary",
          )}
        >
          <Icon
            className={cn("size-4 shrink-0", !unconfirmed && sending && "motion-safe:animate-spin")}
          />
          <span aria-live="polite" className="tabular-nums">
            {unconfirmed
              ? t("chat.feedbackUnconfirmed", { 0: items.length, 1: unconfirmed })
              : sending
                ? t("chat.feedbackSending", { 0: items.length })
                : quantity("chat.feedbackWaiting", items.length)}
          </span>
          <ChevronDown className="size-4 shrink-0 group-data-[state=open]:rotate-180" />
        </Collapsible.Trigger>
      </Collapsible.Root>
    </section>
  );
}
