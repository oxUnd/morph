import { FileLink } from "@/components/files/file-link";
import { Markdown } from "@/components/markdown";
import { messageFiles } from "@/lib/message-files";
import { type QuotedReply, quotedMessage } from "@/lib/quoted-reply";
import type { StreamItem } from "@/lib/stream-reducer";
import { cn } from "@/lib/utils";
import type { ResponseRating } from "@/types/api";
import { ResponseActions } from "./response-actions";

export function ChatMessage({
  author,
  label,
  content,
  delivery,
  feedback,
  sessionId,
  responseId,
  feedbackId,
  feedbackRating,
  onQuote,
}: {
  author: string;
  label?: string;
  content: string;
  feedback?: boolean;
  delivery?: Extract<StreamItem, { kind: "user" }>["delivery"];
  sessionId?: string;
  responseId?: string;
  feedbackId?: string;
  feedbackRating?: ResponseRating;
  onQuote?: (quote: QuotedReply) => void;
}) {
  if (!content) return null;
  const user = author === "user";
  const message = user ? messageFiles(content) : null;
  const input = message ? quotedMessage(message.text) : null;
  return (
    <article
      className={cn(
        "group/message min-w-0",
        user && "rounded-xl border border-primary/10 bg-primary/5 px-4 py-3 dark:bg-primary/10",
      )}
    >
      <div className="mb-1.5 flex h-6 items-center gap-2 text-xs">
        <span className="font-medium">{label || (user ? "You" : "Morph")}</span>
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
      </div>
      {user ? (
        <div>
          {input?.quote && (
            <details className="mb-2 text-xs text-muted-foreground">
              <summary className="cursor-pointer">Quoted Morph response</summary>
              <blockquote className="mt-2 max-h-64 overflow-auto whitespace-pre-wrap break-words border-l-2 border-primary/30 pl-3 leading-6">
                {input.quote}
              </blockquote>
            </details>
          )}
          {input?.text && (
            <p className="whitespace-pre-wrap break-words text-base font-medium leading-7">
              {input.text}
            </p>
          )}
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
        <>
          <Markdown content={content} />
          {sessionId && responseId && onQuote && (
            <ResponseActions
              sessionId={sessionId}
              responseId={responseId}
              feedbackId={feedbackId}
              feedbackRating={feedbackRating}
              content={content}
              onQuote={onQuote}
            />
          )}
        </>
      )}
    </article>
  );
}
