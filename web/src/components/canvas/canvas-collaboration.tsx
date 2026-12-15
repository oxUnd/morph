import { Copy, Loader2 } from "lucide-react";
import { useState } from "react";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { locale, useMessages, valueLabel } from "@/i18n";
import { api, errorMessage } from "@/lib/api";
import type { CanvasStore } from "@/lib/canvas-store";

import { CanvasSelect } from "./canvas-select";

export function CanvasCollaboration({
  store,
  selected,
  onError,
}: {
  store: CanvasStore;
  selected: string[];
  onError: (error: string) => void;
}) {
  const t = useMessages();

  const state = store.getSnapshot();
  const [username, setUsername] = useState("");
  const [role, setRole] = useState("viewer");
  const [comment, setComment] = useState("");
  const [busy, setBusy] = useState(false);
  const [copied, setCopied] = useState(false);
  async function perform(action: () => Promise<void>) {
    if (busy) return;
    setBusy(true);
    try {
      await action();
      await store.sync();
      onError("");
    } catch (error) {
      onError(errorMessage(error));
    } finally {
      setBusy(false);
    }
  }
  return (
    <section
      aria-label={t("canvas.canvasCollaboration")}
      className="max-h-72 shrink-0 space-y-3 overflow-y-auto border-b border-border bg-card p-3 text-xs"
    >
      <div className="flex items-center gap-2">
        <h3 className="flex-1 font-medium">
          {t("canvas.shareDiscuss")} {valueLabel(state.role)}
        </h3>
        <Button
          size="xs"
          variant="outline"
          onClick={() =>
            void perform(async () => {
              await navigator.clipboard.writeText(
                `${location.origin}/canvases/${encodeURIComponent(store.sessionId)}`,
              );
              setCopied(true);
            })
          }
        >
          <Copy />
          {copied ? t("common.copied") : t("canvas.copyBoardLink")}
        </Button>
      </div>
      <p className="text-muted-foreground">{t("canvas.onlyInvitedSignedInAccountsCanOpenThis")}</p>
      {state.role === "owner" && (
        <form
          className="flex flex-wrap gap-2"
          onSubmit={(event) => {
            event.preventDefault();
            void perform(async () => {
              await api.canvasMember(store.sessionId, username.trim(), role);
              setUsername("");
            });
          }}
        >
          <Input
            density="compact"
            aria-label={t("canvas.collaboratorUsername")}
            value={username}
            maxLength={63}
            onChange={(event) => setUsername(event.target.value)}
            placeholder={t("canvas.existingUsername")}
            className="flex-1"
          />
          <CanvasSelect
            aria-label={t("canvas.collaboratorRole")}
            value={role}
            className="w-40"
            onValueChange={(value) => setRole(value)}
            options={[
              { value: "viewer", label: t("canvas.canViewComment") },
              { value: "editor", label: t("common.canEdit") },
            ]}
          />
          <Button size="xs" disabled={busy || !username.trim()}>
            {t("common.invite")}
          </Button>
        </form>
      )}
      <ul className="space-y-1">
        {state.members.map((member) => (
          <li key={member.user_id} className="flex items-center gap-2">
            <span className="min-w-0 flex-1 truncate">
              {member.username} · {valueLabel(member.role)}
            </span>
            {state.role === "owner" && (
              <Button
                size="xs"
                variant="ghost"
                disabled={busy}
                onClick={() =>
                  void perform(() => api.canvasMember(store.sessionId, member.username, "remove"))
                }
              >
                {t("common.removeAccess")}
              </Button>
            )}
          </li>
        ))}
      </ul>
      <form
        className="flex gap-2"
        onSubmit={(event) => {
          event.preventDefault();
          void perform(async () => {
            await api.canvasComment(
              store.sessionId,
              selected.length === 1 ? selected[0] : "",
              comment.trim(),
            );
            setComment("");
          });
        }}
      >
        <Input
          density="compact"
          aria-label={t("canvas.canvasComment")}
          value={comment}
          maxLength={2000}
          onChange={(event) => setComment(event.target.value)}
          placeholder={
            selected.length === 1
              ? t("canvas.commentOnSelectedItem")
              : t("canvas.commentOnThisBoard")
          }
          className="flex-1"
        />
        <Button size="xs" disabled={busy || !comment.trim()}>
          {busy ? <Loader2 className="size-3 animate-spin" /> : t("common.comment")}
        </Button>
      </form>
      <ul className="space-y-2">
        {state.comments
          .filter(
            (entry) => selected.length !== 1 || !entry.item_id || entry.item_id === selected[0],
          )
          .sort((left, right) => right.created_at - left.created_at)
          .map((entry) => (
            <li key={entry.id} className="rounded bg-muted p-2">
              <p className="mb-1 font-medium">
                {entry.author}{" "}
                <span className="font-normal text-muted-foreground">
                  {new Date(entry.created_at * 1000).toLocaleString(locale())}
                </span>
              </p>
              <p className="whitespace-pre-wrap break-words">{entry.text}</p>
            </li>
          ))}
      </ul>
    </section>
  );
}
