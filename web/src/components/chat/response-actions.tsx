import { Check, Copy, Quote, Share2, ThumbsDown, ThumbsUp } from "lucide-react";
import { useEffect, useState } from "react";
import { Button } from "@/components/ui/button";
import { useAuth } from "@/lib/auth";
import type { QuotedReply } from "@/lib/quoted-reply";
import { ResponseShare } from "./response-share";

type Rating = "up" | "down" | null;

export function ResponseActions({
  sessionId,
  responseId,
  content,
  onQuote,
}: {
  sessionId: string;
  responseId: string;
  content: string;
  onQuote: (quote: QuotedReply) => void;
}) {
  const { username } = useAuth();
  const key = `morph.response-rating:${JSON.stringify([username, sessionId, responseId])}`;
  const [rating, setRating] = useState<Rating>(null);
  const [copied, setCopied] = useState(false);
  const [sharing, setSharing] = useState(false);
  const [error, setError] = useState("");
  useEffect(() => {
    setRating(null);
    if (!username) return;
    try {
      const saved = localStorage.getItem(key);
      setRating(saved === "up" || saved === "down" ? saved : null);
    } catch {
      /* Ratings remain usable when browser storage is unavailable. */
    }
  }, [key, username]);
  useEffect(() => {
    if (!copied) return;
    const timer = window.setTimeout(() => setCopied(false), 1600);
    return () => window.clearTimeout(timer);
  }, [copied]);
  function rate(value: Exclude<Rating, null>) {
    const next = rating === value ? null : value;
    setRating(next);
    setError("");
    try {
      if (!username) throw new Error("No signed-in user");
      if (next) localStorage.setItem(key, next);
      else localStorage.removeItem(key);
    } catch {
      setError("Feedback could not be saved in this browser.");
    }
  }
  const buttonClass = "size-8 text-muted-foreground hover:text-foreground";
  return (
    <div className="mt-3">
      <fieldset aria-label="Response actions" className="flex items-center gap-1">
        <Button
          variant="ghost"
          size="icon-sm"
          className={buttonClass}
          aria-label="Copy response"
          title={copied ? "Copied" : "Copy response"}
          onClick={async () => {
            setError("");
            try {
              await navigator.clipboard.writeText(content);
              setCopied(true);
            } catch {
              setError("Could not copy. Check clipboard permissions and try again.");
            }
          }}
        >
          {copied ? <Check /> : <Copy />}
        </Button>
        <Button
          variant="ghost"
          size="icon-sm"
          className={buttonClass}
          aria-label="Quote entire response"
          title="Quote entire response"
          onClick={() => onQuote({ id: responseId, text: content })}
        >
          <Quote />
        </Button>
        <Button
          variant="ghost"
          size="icon-sm"
          className={buttonClass}
          aria-label="Share response"
          title="Share response"
          onClick={() => setSharing(true)}
        >
          <Share2 />
        </Button>
        <span className="mx-1 h-3.5 w-px bg-border" />
        <Button
          variant="ghost"
          size="icon-sm"
          className={buttonClass}
          aria-label="Helpful response"
          aria-pressed={rating === "up"}
          title="Helpful · saved in this browser"
          onClick={() => rate("up")}
        >
          <ThumbsUp className={rating === "up" ? "fill-primary/15 text-primary" : ""} />
        </Button>
        <Button
          variant="ghost"
          size="icon-sm"
          className={buttonClass}
          aria-label="Unhelpful response"
          aria-pressed={rating === "down"}
          title="Unhelpful · saved in this browser"
          onClick={() => rate("down")}
        >
          <ThumbsDown className={rating === "down" ? "fill-primary/15 text-primary" : ""} />
        </Button>
        {copied && (
          <span role="status" className="ml-1 text-[11px] text-muted-foreground">
            Copied
          </span>
        )}
      </fieldset>
      {error && (
        <p role="alert" className="mt-1 text-xs text-destructive">
          {error}
        </p>
      )}
      {sharing && (
        <ResponseShare sessionId={sessionId} content={content} onClose={() => setSharing(false)} />
      )}
    </div>
  );
}
