import * as Collapsible from "@radix-ui/react-collapsible";
import { ChevronDown, Clock3, ListOrdered, Loader2, TriangleAlert } from "lucide-react";
import { Badge } from "@/components/ui/badge";
import { useMessages } from "@/i18n";
import type { StreamItem } from "@/lib/stream-reducer";
import { UserMessageBody } from "./chat-message";

type Feedback = Extract<StreamItem, { kind: "user" }>;

function Delivery({ delivery }: { delivery: Feedback["delivery"] }) {
  const t = useMessages();

  if (delivery === "unconfirmed")
    return (
      <Badge variant="warning" className="whitespace-normal">
        <TriangleAlert className="size-3" />
        {t("chat.turnEndedDeliveryUnconfirmed")}
      </Badge>
    );
  if (delivery === "sending")
    return (
      <Badge variant="secondary">
        <Loader2 className="size-3 motion-safe:animate-spin" />
        {t("common.sending")}
      </Badge>
    );
  return (
    <Badge>
      <Clock3 className="size-3" />
      {t("chat.queuedForThisTurn")}
    </Badge>
  );
}

export function FeedbackQueue({ items, sessionId }: { items: Feedback[]; sessionId: string }) {
  const t = useMessages();

  const unconfirmed = items.filter((item) => item.delivery === "unconfirmed").length;
  return (
    <section
      aria-label={t("chat.pendingFeedback")}
      className="mb-3 overflow-hidden rounded-xl border border-primary/25 bg-card"
    >
      <Collapsible.Root defaultOpen>
        <Collapsible.Trigger className="group flex w-full items-center gap-2.5 px-3 py-2 text-left hover:bg-primary/5 focus-visible:outline-offset-[-2px]">
          <span className="flex size-8 shrink-0 items-center justify-center rounded-lg bg-primary/10 text-primary">
            <ListOrdered className="size-4" />
          </span>
          <span className="flex min-w-0 flex-1 flex-wrap items-center gap-2 text-sm font-medium">
            {t("chat.feedbackQueue")}
            <Badge className="tabular-nums">{items.length}</Badge>
            {unconfirmed > 0 && (
              <Badge variant="warning" className="group-data-[state=open]:hidden">
                {unconfirmed} {t("common.unconfirmed")}
              </Badge>
            )}
          </span>
          <ChevronDown className="size-4 shrink-0 text-muted-foreground group-data-[state=open]:rotate-180" />
        </Collapsible.Trigger>
        <Collapsible.Content>
          <ol className="max-h-[min(24dvh,13rem)] divide-y divide-border overflow-y-auto overscroll-contain border-t border-border">
            {items.map((item, index) => (
              <li key={item.id} className="flex items-start gap-2.5 px-3 py-2.5">
                <span
                  aria-hidden="true"
                  className="w-8 shrink-0 text-center font-mono text-xs leading-6 text-muted-foreground"
                >
                  {String(index + 1).padStart(2, "0")}
                </span>
                <div className="flex min-w-0 flex-1 flex-col-reverse items-start gap-1.5 @min-[560px]/chat:flex-row @min-[560px]/chat:gap-4">
                  <div className="min-w-0 max-w-full flex-1">
                    <UserMessageBody compact content={item.text} sessionId={sessionId} />
                  </div>
                  <div role="status" className="max-w-full shrink-0">
                    <Delivery delivery={item.delivery} />
                  </div>
                </div>
              </li>
            ))}
          </ol>
        </Collapsible.Content>
      </Collapsible.Root>
    </section>
  );
}
