import { Copy, ExternalLink, Link2, Loader2, X } from "lucide-react";
import { useEffect, useRef, useState } from "react";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { api, errorMessage } from "@/lib/api";
import { getAuthSnapshot } from "@/lib/auth";
import { responseFiles } from "@/lib/response-files";
import { type ShareLink, shareUrl } from "@/lib/shares";

export function ResponseShare({
  sessionId,
  responseId,
  content,
  onClose,
}: {
  sessionId: string;
  responseId?: string;
  content: string;
  onClose: () => void;
}) {
  const dialog = useRef<HTMLDialogElement>(null);
  const alive = useRef(false);
  const ownerToken = getAuthSnapshot().token;
  const [files, setFiles] = useState(true);
  const [link, setLink] = useState<ShareLink | null>(null);
  const [busy, setBusy] = useState(true);
  const [ready, setReady] = useState(false);
  const [attempt, setAttempt] = useState(0);
  const [status, setStatus] = useState("");
  const [error, setError] = useState("");
  const references = responseFiles(content).map((file) => file.reference);
  const current = () => alive.current && getAuthSnapshot().token === ownerToken;
  useEffect(() => {
    dialog.current?.showModal();
  }, []);
  // biome-ignore lint/correctness/useExhaustiveDependencies: Retry restarts the lookup for the same response.
  useEffect(() => {
    alive.current = true;
    let active = true;
    setBusy(true);
    setError("");
    setReady(false);
    setLink(null);
    if (responseId) {
      void api
        .responseShare(sessionId, responseId)
        .then((saved) => {
          if (active && getAuthSnapshot().token === ownerToken) {
            if (saved) shareUrl(saved.id);
            setLink(saved);
            setReady(true);
          }
        })
        .catch((failure) => {
          if (active && getAuthSnapshot().token === ownerToken) setError(errorMessage(failure));
        })
        .finally(() => {
          if (active && getAuthSnapshot().token === ownerToken) setBusy(false);
        });
    } else {
      setBusy(false);
    }
    return () => {
      active = false;
      alive.current = false;
    };
  }, [sessionId, responseId, ownerToken, attempt]);

  async function create() {
    if (!responseId || busy || !ready) return;
    setBusy(true);
    setError("");
    setStatus("");
    try {
      const saved = await api.createResponseShare(sessionId, responseId, files ? references : []);
      shareUrl(saved.id);
      if (current()) {
        setLink(saved);
        setStatus("Sharing link created.");
      }
    } catch (failure) {
      if (current()) setError(errorMessage(failure));
    } finally {
      if (current()) setBusy(false);
    }
  }

  async function revoke() {
    if (!responseId || busy) return;
    setBusy(true);
    setError("");
    setStatus("");
    try {
      await api.revokeResponseShare(sessionId, responseId);
      if (current()) {
        setLink(null);
        setStatus("Link revoked. It can no longer be opened.");
      }
    } catch (failure) {
      if (current()) setError(errorMessage(failure));
    } finally {
      if (current()) setBusy(false);
    }
  }

  return (
    <dialog
      ref={dialog}
      aria-labelledby="share-response-title"
      onClose={onClose}
      className="m-auto w-[min(440px,calc(100%-32px))] rounded-xl border border-border bg-popover p-5 text-foreground shadow-xl backdrop:bg-black/25"
    >
      <div className="mb-3 flex items-center justify-between gap-4">
        <h2 id="share-response-title" className="text-base font-medium">
          Share this response
        </h2>
        <Button variant="ghost" size="icon-sm" aria-label="Close sharing" onClick={onClose}>
          <X />
        </Button>
      </div>
      <p className="text-sm leading-6 text-muted-foreground">
        Only this response is included. Anyone with the link can view it without signing in. Other
        messages and execution details stay in the conversation.
      </p>
      {!link && references.length > 0 && (
        <label className="my-4 flex items-center gap-2 text-sm">
          <input
            type="checkbox"
            checked={files}
            disabled={busy}
            onChange={(event) => setFiles(event.target.checked)}
          />
          Include referenced files ({references.length})
        </label>
      )}
      {link && (
        <div className="my-4">
          <label htmlFor="sharing-link" className="mb-1 block text-xs text-muted-foreground">
            Sharing link
          </label>
          <Input
            id="sharing-link"
            value={shareUrl(link.id)}
            readOnly
            onFocus={(event) => event.target.select()}
          />
          <p className="mt-2 text-xs leading-5 text-muted-foreground">
            This is a fixed copy. Later conversation and file changes are not shared.
          </p>
        </div>
      )}
      <div className="mt-4 flex flex-wrap gap-2">
        {link ? (
          <>
            <Button
              disabled={busy}
              onClick={async () => {
                setError("");
                setStatus("");
                try {
                  await navigator.clipboard.writeText(shareUrl(link.id));
                  if (current()) setStatus("Link copied.");
                } catch {
                  if (current())
                    setError("Could not copy. Select the link above and copy it manually.");
                }
              }}
            >
              <Copy />
              Copy link
            </Button>
            <Button variant="outline" asChild>
              <a href={shareUrl(link.id)} target="_blank" rel="noreferrer noopener">
                <ExternalLink />
                Open link
              </a>
            </Button>
            <Button variant="ghost" disabled={busy} onClick={revoke}>
              Revoke link
            </Button>
          </>
        ) : (
          <Button disabled={busy || !ready || !responseId} onClick={create}>
            {busy ? <Loader2 className="animate-spin" /> : <Link2 />}Create link
          </Button>
        )}
        {!ready && responseId && error && (
          <Button
            variant="outline"
            disabled={busy}
            onClick={() => setAttempt((value) => value + 1)}
          >
            Retry
          </Button>
        )}
      </div>
      {!responseId && (
        <p className="mt-3 text-xs text-muted-foreground">
          Sharing is available once this response is saved.
        </p>
      )}
      {status && (
        <p role="status" className="mt-3 text-xs text-muted-foreground">
          {status}
        </p>
      )}
      {error && (
        <p role="alert" className="mt-3 text-xs text-destructive">
          {error}
        </p>
      )}
    </dialog>
  );
}
