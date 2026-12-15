import { type InfiniteData, useQueryClient } from "@tanstack/react-query";
import { Check, Copy, Quote, Share2, ThumbsDown, ThumbsUp } from "lucide-react";
import { useEffect, useRef, useState } from "react";
import { Button } from "@/components/ui/button";
import { useMessages } from "@/i18n";
import { api, errorMessage } from "@/lib/api";
import { getAuthSnapshot, useAuth } from "@/lib/auth";
import { queryKeys } from "@/lib/query-keys";
import type { QuotedReply } from "@/lib/quoted-reply";
import type { MessageListResponse, ResponseRating } from "@/types/api";
import { ResponseShare } from "./response-share";

export function ResponseActions({
  sessionId,
  responseId,
  feedbackId,
  feedbackRating,
  content,
  onQuote,
}: {
  sessionId: string;
  responseId: string;
  feedbackId?: string;
  feedbackRating?: ResponseRating;
  content: string;
  onQuote: (quote: QuotedReply) => void;
}) {
  const t = useMessages();

  const { username, token } = useAuth();
  const queryClient = useQueryClient();
  const key = JSON.stringify([username, token, sessionId, feedbackId]);
  const currentKey = useRef(key);
  const pending = useRef<string | null>(null);
  currentKey.current = key;
  const [saved, setSaved] = useState({ key, rating: feedbackRating ?? null });
  const [savingKey, setSavingKey] = useState<string | null>(null);
  const [copied, setCopied] = useState(false);
  const [sharing, setSharing] = useState(false);
  const [error, setError] = useState("");
  const rating = saved.key === key ? saved.rating : (feedbackRating ?? null);
  const saving = savingKey === key;
  useEffect(() => {
    currentKey.current = key;
    setSaved({ key, rating: feedbackRating ?? null });
    setError("");
    return () => {
      currentKey.current = "";
    };
  }, [key, feedbackRating]);
  useEffect(() => {
    if (!copied) return;
    const timer = window.setTimeout(() => setCopied(false), 1600);
    return () => window.clearTimeout(timer);
  }, [copied]);
  async function rate(value: Exclude<ResponseRating, null>) {
    if (!feedbackId || !username || !token || pending.current === key) return;
    const next = rating === value ? null : value;
    pending.current = key;
    setSavingKey(key);
    setError("");
    const stillCurrent = () => currentKey.current === key && getAuthSnapshot().token === token;
    try {
      await queryClient.cancelQueries({ queryKey: queryKeys.messages(sessionId) });
      if (!stillCurrent()) return;
      const result = await api.setResponseFeedback(sessionId, feedbackId, next);
      if (!stillCurrent()) return;
      await queryClient.cancelQueries({ queryKey: queryKeys.messages(sessionId) });
      if (!stillCurrent()) return;
      setSaved({ key, rating: result.rating });
      queryClient.setQueryData<InfiniteData<MessageListResponse>>(
        queryKeys.messages(sessionId),
        (history) =>
          history && {
            ...history,
            pages: history.pages.map((page) => ({
              ...page,
              items: page.items.map((message) =>
                message.feedback_id === feedbackId
                  ? { ...message, feedback_rating: result.rating }
                  : message,
              ),
            })),
          },
      );
    } catch (cause) {
      if (stillCurrent()) setError(t("chat.feedbackCouldNotBeSaved", { 0: errorMessage(cause) }));
    } finally {
      if (pending.current === key) pending.current = null;
      setSavingKey((active) => (active === key ? null : active));
    }
  }
  const buttonClass = "size-8 text-muted-foreground hover:text-foreground";
  return (
    <div className="mt-3">
      <fieldset
        aria-busy={saving}
        aria-label={t("chat.responseActions")}
        className="flex items-center gap-1"
      >
        <Button
          variant="ghost"
          size="icon-sm"
          className={buttonClass}
          aria-label={t("common.copyResponse")}
          title={copied ? t("common.copied") : t("common.copyResponse")}
          onClick={async () => {
            setError("");
            try {
              await navigator.clipboard.writeText(content);
              setCopied(true);
            } catch {
              setError(t("chat.couldNotCopyCheckClipboardPermissionsAndTry"));
            }
          }}
        >
          {copied ? <Check /> : <Copy />}
        </Button>
        <Button
          variant="ghost"
          size="icon-sm"
          className={buttonClass}
          aria-label={t("chat.quoteEntireResponse")}
          title={t("chat.quoteEntireResponse")}
          onClick={() => onQuote({ id: responseId, text: content })}
        >
          <Quote />
        </Button>
        <Button
          variant="ghost"
          size="icon-sm"
          className={buttonClass}
          aria-label={t("chat.shareResponse")}
          title={t("chat.shareResponse")}
          onClick={() => setSharing(true)}
        >
          <Share2 />
        </Button>
        <span className="mx-1 h-3.5 w-px bg-border" />
        <Button
          variant="ghost"
          size="icon-sm"
          className={buttonClass}
          aria-label={t("chat.helpfulResponse")}
          aria-pressed={rating === "up"}
          title={feedbackId ? t("common.helpful") : t("chat.availableAfterTheResponseIsSaved")}
          disabled={!feedbackId || !token || saving}
          onClick={() => rate("up")}
        >
          <ThumbsUp className={rating === "up" ? "fill-primary/15 text-primary" : ""} />
        </Button>
        <Button
          variant="ghost"
          size="icon-sm"
          className={buttonClass}
          aria-label={t("chat.unhelpfulResponse")}
          aria-pressed={rating === "down"}
          title={feedbackId ? t("common.unhelpful") : t("chat.availableAfterTheResponseIsSaved")}
          disabled={!feedbackId || !token || saving}
          onClick={() => rate("down")}
        >
          <ThumbsDown className={rating === "down" ? "fill-primary/15 text-primary" : ""} />
        </Button>
        {copied && (
          <span role="status" className="ml-1 text-caption text-muted-foreground">
            {t("common.copied")}
          </span>
        )}
      </fieldset>
      {error && (
        <p role="alert" className="mt-1 text-xs text-destructive">
          {error}
        </p>
      )}
      {sharing && (
        <ResponseShare
          key={key}
          sessionId={sessionId}
          responseId={feedbackId}
          content={content}
          onClose={() => setSharing(false)}
        />
      )}
    </div>
  );
}
