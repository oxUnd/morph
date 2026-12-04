import { Check, Copy } from "lucide-react";
import { useState } from "react";
import { Markdown } from "@/components/markdown";
import { Button } from "@/components/ui/button";
import type { StreamItem } from "@/lib/stream-reducer";

export function ChatMessage({
  author,
  content,
  delivery,
  feedback,
}: {
  author: string;
  content: string;
  feedback?: boolean;
  delivery?: Extract<StreamItem, { kind: "user" }>["delivery"];
}) {
  const [copied, setCopied] = useState(false);
  if (!content) return null;
  const user = author === "user";
  return (
    <article className="group/message min-w-0">
      <div className="mb-1.5 flex h-6 items-center gap-2 text-xs">
        <span className="font-medium">{user ? "You" : "Morph"}</span>
        {user && delivery && (delivery !== "delivered" || feedback) && (
          <span className="text-[11px] text-muted-foreground">
            {delivery === "delivered"
              ? "Added to model context"
              : delivery === "sending"
                ? "Sending…"
                : delivery === "queued"
                  ? "Queued for this turn"
                  : "Turn ended · delivery unconfirmed"}
          </span>
        )}
        {!user && (
          <Button
            aria-label="Copy message"
            size="icon-sm"
            variant="ghost"
            className="size-6 text-muted-foreground opacity-0 group-hover/message:opacity-100 focus-visible:opacity-100"
            onClick={async () => {
              try {
                await navigator.clipboard.writeText(content);
                setCopied(true);
                window.setTimeout(() => setCopied(false), 1400);
              } catch {
                setCopied(false);
              }
            }}
          >
            {copied ? <Check /> : <Copy />}
          </Button>
        )}
      </div>
      {user ? (
        <p className="whitespace-pre-wrap break-words text-base font-medium leading-7">{content}</p>
      ) : (
        <Markdown content={content} />
      )}
    </article>
  );
}
