import { useQuery, useQueryClient } from "@tanstack/react-query";
import { History, Sparkles, Trash2 } from "lucide-react";
import { useState } from "react";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { api, errorMessage } from "@/lib/api";
import { canvasSchema, canvasSelection } from "@/lib/canvas";
import type { CanvasStore } from "@/lib/canvas-store";
import { appendCanvas } from "@/lib/canvas-template";

import { CanvasMenu } from "./canvas-menu";
import { CanvasSelect } from "./canvas-select";

export function CanvasCloudTemplates({
  store,
  selected,
  onSelect,
  onError,
}: {
  store: CanvasStore;
  selected: string[];
  onSelect: (ids: string[]) => void;
  onError: (error: string) => void;
}) {
  const client = useQueryClient();
  const [name, setName] = useState("");
  const [visibility, setVisibility] = useState("personal");
  const [busy, setBusy] = useState(false);
  const key = ["canvas-templates", store.sessionId];
  const templates = useQuery({
    queryKey: key,
    queryFn: () => api.canvasResources(store.sessionId, "template"),
    enabled: store.getSnapshot().serverRuns,
    retry: false,
  });
  async function perform(action: () => Promise<void>) {
    if (busy) return;
    setBusy(true);
    try {
      await action();
      await client.invalidateQueries({ queryKey: key });
    } catch (error) {
      onError(errorMessage(error));
    } finally {
      setBusy(false);
    }
  }
  return (
    <section
      aria-label="Synced workflow templates"
      className="mb-3 space-y-2 border-b border-border pb-3 text-xs"
    >
      <p className="text-muted-foreground">
        Synced templates are available across devices. Board templates are visible to invited
        members.
      </p>
      {templates.data?.items.map((template) => (
        <div key={template.id} className="flex gap-1">
          <Button
            size="xs"
            variant="ghost"
            className="min-w-0 flex-1 justify-start truncate"
            disabled={busy || store.getSnapshot().role === "viewer"}
            onClick={() =>
              void perform(async () => {
                const resource = await api.canvasResource(store.sessionId, "template", template.id);
                const snapshot = store.getSnapshot().document;
                const merged = appendCanvas(
                  snapshot,
                  canvasSchema.parse(resource.value.document),
                  true,
                );
                store.change(merged);
                if (store.getSnapshot().error) throw new Error(store.getSnapshot().error as string);
                onSelect(merged.items.slice(snapshot.items.length).map((item) => item.id));
                if (resource.value.references_cleared)
                  onError(
                    "Template reused. Its files belonged to another owner; add your own references before running.",
                  );
              })
            }
          >
            <Sparkles />
            {template.name || "Untitled template"}
          </Button>
          <Button
            size="icon-xs"
            variant="ghost"
            aria-label={`Delete synced template ${template.name}`}
            disabled={busy || store.getSnapshot().role === "viewer"}
            onClick={() =>
              void perform(() =>
                api.removeCanvasResource(
                  store.sessionId,
                  "template",
                  template.id,
                  template.revision,
                ),
              )
            }
          >
            <Trash2 />
          </Button>
        </div>
      ))}
      {templates.isError && (
        <p role="alert">
          Could not load synced templates.{" "}
          <Button size="xs" variant="ghost" onClick={() => void templates.refetch()}>
            Retry
          </Button>
        </p>
      )}
      {store.getSnapshot().role !== "viewer" && (
        <form
          className="space-y-2"
          onSubmit={(event) => {
            event.preventDefault();
            void perform(async () => {
              const source = store.getSnapshot().document;
              const ids = canvasSelection(
                source.items,
                selected.length ? selected : source.items.map((item) => item.id),
              );
              const document = canvasSchema.parse({
                ...source,
                items: source.items
                  .filter((item) => ids.has(item.id))
                  .map((item) =>
                    item.group && !ids.has(item.group) ? { ...item, group: undefined } : item,
                  ),
                edges: source.edges?.filter((edge) => ids.has(edge.source) && ids.has(edge.target)),
              });
              await api.putCanvasResource(store.sessionId, "template", crypto.randomUUID(), "0", {
                name: name.trim(),
                visibility,
                document,
              });
              setName("");
            });
          }}
        >
          <Input
            density="compact"
            aria-label="Synced template name"
            maxLength={200}
            value={name}
            onChange={(event) => setName(event.target.value)}
            placeholder="Template name"
          />
          <div className="flex gap-2">
            <CanvasSelect
              aria-label="Template visibility"
              value={visibility}
              className="flex-1"
              onValueChange={(value) => setVisibility(value)}
              options={[
                { value: "personal", label: "Only me · all devices" },
                { value: "board", label: "This board's members" },
              ]}
            />
            <Button size="xs" disabled={busy || !name.trim()}>
              Save synced template
            </Button>
          </div>
        </form>
      )}
    </section>
  );
}

export function CanvasProjectHistory({
  store,
  onError,
}: {
  store: CanvasStore;
  onError: (error: string) => void;
}) {
  const [open, setOpen] = useState(false);
  const [busy, setBusy] = useState(false);
  const history = useQuery({
    queryKey: ["canvas-history", store.sessionId],
    queryFn: () => api.canvasResources(store.sessionId, "history"),
    enabled: open && store.getSnapshot().serverRuns,
    retry: false,
  });
  if (!store.getSnapshot().serverRuns || store.getSnapshot().role === "viewer") return null;
  return (
    <CanvasMenu
      label="Canvas project history"
      align="end"
      open={open}
      onOpenChange={setOpen}
      trigger={
        <Button
          size="toolbar-icon"
          variant="ghost"
          aria-label="Project history"
          title="Project history"
        >
          <History />
        </Button>
      }
    >
      <p className="p-2 text-xs text-muted-foreground">
        Restore a saved board snapshot. The current board is retained in history when the
        restoration saves.
      </p>
      {history.isPending && (
        <p role="status" className="p-2 text-xs">
          Loading history…
        </p>
      )}
      {history.data?.items.map((entry) => (
        <Button
          size="xs"
          key={entry.id}
          variant="ghost"
          className="w-full justify-between"
          disabled={busy}
          onClick={() => {
            if (busy) return;
            setBusy(true);
            void api
              .canvasResource(store.sessionId, "history", entry.id)
              .then((resource) => {
                store.change(canvasSchema.parse(resource.value.document));
                if (store.getSnapshot().error) throw new Error(store.getSnapshot().error as string);
                setOpen(false);
              })
              .catch((error) => onError(errorMessage(error)))
              .finally(() => setBusy(false));
          }}
        >
          {new Date(entry.updated_at).toLocaleString()}
          <span>Restore</span>
        </Button>
      ))}
      {history.isError && (
        <p role="alert" className="p-2 text-xs">
          Could not load history.{" "}
          <Button size="xs" variant="ghost" onClick={() => void history.refetch()}>
            Retry
          </Button>
        </p>
      )}
      {history.data && !history.data.items.length && (
        <p className="p-2 text-xs text-muted-foreground">Previous saved boards will appear here.</p>
      )}
    </CanvasMenu>
  );
}
