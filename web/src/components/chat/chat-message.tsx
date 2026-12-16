import { FileLink } from "@/components/files/file-link";
import { Markdown } from "@/components/markdown";
import { useMessages, valueLabel } from "@/i18n";
import { useCanvas } from "@/lib/canvas-context";
import type { CanvasQuestion } from "@/lib/canvas-question";
import { messageResources, resourceMentions } from "@/lib/input-resources";
import { fileMessageDisplay, messageFiles } from "@/lib/message-files";
import { type QuotedReply, quotedMessage } from "@/lib/quoted-reply";
import type { StreamItem } from "@/lib/stream-reducer";
import { cn } from "@/lib/utils";
import type { ResponseRating } from "@/types/api";
import { CanvasQuestionBody } from "./canvas-question";
import { ResourceIcon, ResourceLink } from "./resource-link";
import { ResponseActions } from "./response-actions";

function UserMessageText({ text }: { text: string }) {
  const parts = [];
  let offset = 0;
  for (const mention of resourceMentions(text)) {
    parts.push(text.slice(offset, mention.start));
    parts.push(
      <ResourceLink
        key={mention.start}
        resource={mention.resource}
        className="rounded border border-primary/20 bg-primary/5 px-1"
      >
        @{mention.name}
      </ResourceLink>,
    );
    offset = mention.end;
  }
  parts.push(text.slice(offset));
  return <>{parts}</>;
}

export function ChatMessage({
  author,
  assignmentDetails,
  questions,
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
  assignmentDetails?: string;
  questions?: CanvasQuestion[];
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
  const t = useMessages();

  if (!content) return null;
  const user = author === "user";
  return (
    <article
      className={cn(
        "group/message min-w-0 text-left",
        user && "-mx-4 rounded-xl bg-primary/5 px-4 py-3 dark:bg-primary/10",
      )}
    >
      <div className="mb-1.5 flex h-6 items-center gap-2 text-xs">
        <span className="font-medium">{label || (user ? t("common.you") : "Morph")}</span>
        {user && !!questions?.length && (
          <span className="text-caption text-muted-foreground">· {t("chat.canvasOrigin")}</span>
        )}
        {user && delivery && (delivery !== "delivered" || feedback) && (
          <span className="text-caption text-muted-foreground">
            {delivery === "delivered"
              ? t("chat.addedToModelContext")
              : delivery === "sending"
                ? t("common.sending")
                : delivery === "queued"
                  ? t("chat.queuedForThisTurn")
                  : t("chat.turnEndedDeliveryUnconfirmed")}
          </span>
        )}
      </div>
      {user ? (
        questions?.length ? (
          <CanvasQuestionBody questions={questions} sessionId={sessionId} />
        ) : (
          <UserMessageBody content={content} sessionId={sessionId} />
        )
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
      {user && assignmentDetails && (
        <details className="mt-2 text-xs text-muted-foreground">
          <summary className="cursor-pointer hover:text-foreground">
            {t("chat.originalAssignment")}
          </summary>
          <p className="mt-2 max-h-64 overflow-auto whitespace-pre-wrap leading-5 [overflow-wrap:anywhere]">
            {assignmentDetails}
          </p>
        </details>
      )}
    </article>
  );
}

export function UserMessageBody({
  content,
  sessionId,
  compact = false,
}: {
  content: string;
  sessionId?: string;
  compact?: boolean;
}) {
  const t = useMessages();

  const canvas = useCanvas();
  const resources = messageResources(fileMessageDisplay(content), sessionId ?? canvas?.sessionId);
  const message = messageFiles(resources.text);
  const input = quotedMessage(message.text);
  return (
    <div>
      {input?.quote && (
        <details className="mb-2 text-xs text-muted-foreground">
          <summary className="cursor-pointer">{t("chat.quotedMorphResponse")}</summary>
          <blockquote className="mt-2 max-h-64 overflow-auto whitespace-pre-wrap break-words border-l-2 border-primary/30 pl-3 leading-6">
            {input.quote}
          </blockquote>
        </details>
      )}
      {input?.text && (
        <p
          className={cn(
            "whitespace-pre-wrap [overflow-wrap:anywhere]",
            compact ? "text-sm leading-6" : "text-base leading-7",
          )}
        >
          <UserMessageText text={input.text} />
        </p>
      )}
      {!!message?.files.length && (
        <ul aria-label={t("chat.messageAttachments")} className="mt-3 flex flex-wrap gap-3 text-xs">
          {message.files.map(({ name, reference }) => (
            <li key={`${reference.root}:${reference.path}`}>
              <FileLink reference={reference}>{name}</FileLink>
            </li>
          ))}
        </ul>
      )}
      {!!resources?.resources.length && (
        <ul
          aria-label={t("chat.messageResourceAttachments")}
          className="mt-3 flex flex-wrap gap-2 text-xs"
        >
          {resources.resources.map((resource) => (
            <li
              key={resource.uri}
              className="min-w-0 max-w-full rounded border border-border bg-background px-2 py-1.5"
            >
              <ResourceLink resource={resource}>
                <ResourceIcon kind={resource.kind} />
                <span className="truncate">{resource.name}</span>
                <span className="text-caption text-muted-foreground">
                  {valueLabel(resource.kind)}
                </span>
              </ResourceLink>
            </li>
          ))}
        </ul>
      )}
    </div>
  );
}
