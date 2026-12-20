import { useQueryClient } from "@tanstack/react-query";
import { Check, Loader2, Pencil, X } from "lucide-react";
import { useState } from "react";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { PanelTitle } from "@/components/ui/panel-header";
import { useMessages } from "@/i18n";
import { api, errorMessage } from "@/lib/api";
import { queryKeys } from "@/lib/query-keys";

export function ConversationTitle({
  sessionId,
  title,
  heading = "h1",
}: {
  sessionId: string;
  title: string;
  heading?: "h1" | "h2";
}) {
  const t = useMessages();

  const client = useQueryClient();
  const [editing, setEditing] = useState(false);
  const [name, setName] = useState(title);
  const [saving, setSaving] = useState(false);
  const [error, setError] = useState("");
  async function save() {
    if (!name.trim() || saving) return;
    setSaving(true);
    setError("");
    try {
      await api.renameSession(sessionId, name.trim());
      await client.invalidateQueries({ queryKey: queryKeys.sessions });
      setEditing(false);
    } catch (failure) {
      setError(errorMessage(failure));
    } finally {
      setSaving(false);
    }
  }
  return (
    <div className="relative min-w-0 flex-1">
      {editing ? (
        <form
          className="flex max-w-md items-center gap-1"
          onSubmit={(event) => {
            event.preventDefault();
            void save();
          }}
        >
          <Input
            aria-label={t("chat.conversationTitle")}
            value={name}
            disabled={saving}
            maxLength={120}
            onChange={(event) => setName(event.target.value)}
            onKeyDown={(event) => {
              if (event.key === "Escape" && !saving) {
                setEditing(false);
                setError("");
              }
            }}
            ref={(input) => input?.focus()}
            density="compact"
          />
          <Button
            size="icon-sm"
            variant="ghost"
            aria-label={t("chat.saveConversationTitle")}
            disabled={saving || !name.trim()}
          >
            {saving ? <Loader2 className="animate-spin" /> : <Check />}
          </Button>
          <Button
            type="button"
            size="icon-sm"
            variant="ghost"
            aria-label={t("chat.cancelTitleEditing")}
            disabled={saving}
            onClick={() => {
              setEditing(false);
              setError("");
            }}
          >
            <X />
          </Button>
        </form>
      ) : (
        <div className="group/title flex min-w-0 items-center gap-1">
          <PanelTitle
            as={heading}
            title={title}
            className={
              heading === "h2" ? "line-clamp-3 whitespace-normal wrap-anywhere" : undefined
            }
          >
            {title || t("common.conversation")}
          </PanelTitle>
          <Button
            size="icon-compact"
            variant="ghost"
            className="shrink-0 text-muted-foreground sm:opacity-50 sm:group-hover/title:opacity-100 focus-visible:opacity-100"
            aria-label={t("chat.renameConversation")}
            title={t("chat.renameConversation")}
            onClick={() => {
              setName(title);
              setError("");
              setEditing(true);
            }}
          >
            <Pencil className="size-3" />
          </Button>
        </div>
      )}
      {error && (
        <p
          role="alert"
          className="absolute left-0 top-full z-40 mt-2 w-64 max-w-[calc(100vw-2rem)] break-words rounded-md border border-destructive/20 bg-popover p-3 text-xs text-destructive shadow-md"
        >
          {error}
        </p>
      )}
    </div>
  );
}
