import { Copy, ExternalLink, Link2, Loader2 } from "lucide-react";
import { useEffect, useRef, useState } from "react";
import { Button } from "@/components/ui/button";
import { CloseButton } from "@/components/ui/close-button";
import { Dialog } from "@/components/ui/dialog";
import { Input } from "@/components/ui/input";
import { useMessages } from "@/i18n";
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
  const t = useMessages();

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
        setStatus(t("chat.sharingLinkCreated"));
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
        setStatus(t("chat.linkRevokedItCanNoLongerBeOpened"));
      }
    } catch (failure) {
      if (current()) setError(errorMessage(failure));
    } finally {
      if (current()) setBusy(false);
    }
  }

  return (
    <Dialog
      ref={dialog}
      aria-labelledby="share-response-title"
      onClose={onClose}
      className="w-[min(440px,calc(100%-32px))]"
    >
      <div className="mb-3 flex items-center justify-between gap-4">
        <h2 id="share-response-title" className="text-base font-medium">
          {t("chat.shareThisResponse")}
        </h2>
        <CloseButton aria-label={t("common.closeSharing")} onClick={onClose} />
      </div>
      <p className="text-sm leading-6 text-muted-foreground">
        {t("chat.onlyThisResponseIsIncludedAnyoneWithThe")}
      </p>
      {!link && references.length > 0 && (
        <label className="my-4 flex items-center gap-2 text-sm">
          <Input
            type="checkbox"
            checked={files}
            disabled={busy}
            onChange={(event) => setFiles(event.target.checked)}
          />
          {t("chat.includeReferencedFiles")}
          {references.length})
        </label>
      )}
      {link && (
        <div className="my-4">
          <label htmlFor="sharing-link" className="mb-1 block text-xs text-muted-foreground">
            {t("common.sharingLink")}
          </label>
          <Input
            id="sharing-link"
            value={shareUrl(link.id)}
            readOnly
            onFocus={(event) => event.target.select()}
          />
          <p className="mt-2 text-xs leading-5 text-muted-foreground">
            {t("chat.thisIsAFixedCopyLaterConversationAnd")}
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
                  if (current()) setStatus(t("common.linkCopied"));
                } catch {
                  if (current()) setError(t("chat.couldNotCopySelectTheLinkAboveAnd"));
                }
              }}
            >
              <Copy />
              {t("common.copyLink")}
            </Button>
            <Button variant="outline" asChild>
              <a href={shareUrl(link.id)} target="_blank" rel="noreferrer noopener">
                <ExternalLink />
                {t("common.openLink")}
              </a>
            </Button>
            <Button variant="ghost" disabled={busy} onClick={revoke}>
              {t("common.revokeLink")}
            </Button>
          </>
        ) : (
          <Button disabled={busy || !ready || !responseId} onClick={create}>
            {busy ? <Loader2 className="animate-spin" /> : <Link2 />}
            {t("common.createLink")}
          </Button>
        )}
        {!ready && responseId && error && (
          <Button
            variant="outline"
            disabled={busy}
            onClick={() => setAttempt((value) => value + 1)}
          >
            {t("common.retry")}
          </Button>
        )}
      </div>
      {!responseId && (
        <p className="mt-3 text-xs text-muted-foreground">
          {t("chat.sharingIsAvailableOnceThisResponseIsSaved")}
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
    </Dialog>
  );
}
