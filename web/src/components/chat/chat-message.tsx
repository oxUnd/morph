import { Check, Copy } from "lucide-react";
import { useState } from "react";
import { FileLink } from "@/components/files/file-link";
import { Markdown } from "@/components/markdown";
import { Button } from "@/components/ui/button";
import { messageFiles } from "@/lib/message-files";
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
  const message = user ? messageFiles(content) : null;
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
        <div>
          <p className="whitespace-pre-wrap break-words text-base font-medium leading-7">
            {message?.text}
          </p>
          {!!message?.files.length && (
            <ul aria-label="Message attachments" className="mt-3 flex flex-wrap gap-3 text-xs">
              {message.files.map(({ name, reference }) => (
                <li key={`${reference.root}:${reference.path}`}>
                  <FileLink reference={reference}>{name}</FileLink>
                </li>
              ))}
            </ul>
          )}
        </div>
      ) : (
        <Markdown content={content} />
      )}
    </article>
  );
}
