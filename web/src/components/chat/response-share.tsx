import { Download, Loader2, X } from "lucide-react";
import { useEffect, useRef, useState } from "react";
import { Button } from "@/components/ui/button";
import { errorMessage } from "@/lib/api";

export function ResponseShare({
  sessionId,
  content,
  onClose,
}: {
  sessionId: string;
  content: string;
  onClose: () => void;
}) {
  const dialog = useRef<HTMLDialogElement>(null);
  const [images, setImages] = useState(false);
  const [busy, setBusy] = useState(false);
  const [status, setStatus] = useState("");
  const [error, setError] = useState("");
  const mounted = useRef(true);
  useEffect(() => {
    mounted.current = true;
    dialog.current?.showModal();
    return () => {
      mounted.current = false;
    };
  }, []);
  return (
    <dialog
      ref={dialog}
      aria-labelledby="share-response-title"
      onClose={onClose}
      className="m-auto w-[min(440px,calc(100%-32px))] rounded-xl border border-border bg-background p-5 text-foreground shadow-xl backdrop:bg-black/25"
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
        Only this response is included. Other messages and execution details stay in the
        conversation.
      </p>
      <label className="my-4 flex items-center gap-2 text-sm">
        <input
          type="checkbox"
          checked={images}
          disabled={busy}
          onChange={(event) => setImages(event.target.checked)}
        />
        Include referenced images in the HTML file
      </label>
      <div className="flex flex-wrap gap-2">
        <Button
          variant="outline"
          disabled={busy}
          onClick={async () => {
            setError("");
            setStatus("");
            try {
              await navigator.clipboard.writeText(content);
              setStatus("Response copied.");
            } catch {
              setError("Could not copy. Check clipboard permissions and try again.");
            }
          }}
        >
          Copy text
        </Button>
        <Button
          disabled={busy}
          onClick={async () => {
            setBusy(true);
            setError("");
            setStatus("");
            try {
              const { downloadResponse, exportResponse } = await import("@/lib/response-export");
              const html = await exportResponse(sessionId, content, images);
              if (mounted.current) {
                downloadResponse(html);
                setStatus("HTML file exported.");
              }
            } catch (failure) {
              if (mounted.current) setError(errorMessage(failure));
            } finally {
              if (mounted.current) setBusy(false);
            }
          }}
        >
          {busy ? <Loader2 className="animate-spin" /> : <Download />}Export HTML
        </Button>
      </div>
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
