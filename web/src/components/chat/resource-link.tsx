import * as Popover from "@radix-ui/react-popover";
import { useQuery } from "@tanstack/react-query";
import { FileText, Frame, LayoutTemplate, PanelsTopLeft, Sparkles } from "lucide-react";
import { type ReactNode, useState } from "react";
import { FileLink } from "@/components/files/file-link";
import { api } from "@/lib/api";
import { canvasSelection } from "@/lib/canvas";
import { useCanvas } from "@/lib/canvas-context";
import { canvasBoardItems, canvasReferenceLabel } from "@/lib/canvas-creative";
import { canvasReference, type InputResource, resourceFile } from "@/lib/input-resources";
import { cn } from "@/lib/utils";

function TemplateReference({
  resource,
  reference,
  children,
  className,
}: {
  resource: InputResource;
  reference: NonNullable<ReturnType<typeof canvasReference>>;
  children: ReactNode;
  className?: string;
}) {
  const [open, setOpen] = useState(false);
  const query = useQuery({
    queryKey: ["input-template", reference.session, reference.template],
    queryFn: () => api.canvasResource(reference.session, "template", reference.template ?? ""),
    enabled: open,
    retry: false,
  });
  const document = query.data?.value.document;
  const chosen = document?.items.find((item) => item.id === reference.item);
  const scope = chosen && document ? canvasSelection(document.items, [chosen.id]) : null;
  const items = document
    ? canvasBoardItems(document).filter((item) => !scope || scope.has(item.id))
    : [];
  return (
    <Popover.Root open={open} onOpenChange={setOpen}>
      <Popover.Trigger asChild>
        <button type="button" className={className} title={resource.uri}>
          {children}
        </button>
      </Popover.Trigger>
      <Popover.Portal>
        <Popover.Content
          aria-label="Template reference preview"
          side="top"
          collisionPadding={12}
          className="z-50 max-h-[70dvh] w-[min(26rem,calc(100vw-2rem))] overflow-auto rounded-lg border border-border bg-popover p-3 text-xs shadow-lg"
        >
          <div className="mb-2 flex items-center justify-between gap-2">
            <strong>{resource.name}</strong>
            <Popover.Close
              className="rounded px-2 py-1 hover:bg-muted"
              aria-label="Close template preview"
            >
              ×
            </Popover.Close>
          </div>
          {query.isPending && <p role="status">Loading template…</p>}
          {query.isError && <p role="alert">This template is unavailable or access was revoked.</p>}
          {items.map((item) => (
            <div key={item.id} className="mt-2 rounded border border-border p-2">
              <div className="flex items-center gap-1.5">
                <ResourceIcon kind={item.kind} />
                <span className="truncate font-medium">{canvasReferenceLabel(item)}</span>
                <span className="ml-auto text-muted-foreground">{item.kind}</span>
              </div>
              {item.kind === "note" && (
                <p className="mt-1 line-clamp-4 whitespace-pre-wrap text-muted-foreground">
                  {item.text}
                </p>
              )}
              {item.kind === "generation" && (
                <p className="mt-1 line-clamp-3 whitespace-pre-wrap text-muted-foreground">
                  {item.prompt}
                </p>
              )}
            </div>
          ))}
        </Popover.Content>
      </Popover.Portal>
    </Popover.Root>
  );
}

export function ResourceIcon({
  kind,
  className,
}: {
  kind: InputResource["kind"];
  className?: string;
}) {
  const Icon =
    kind === "frame"
      ? Frame
      : kind === "canvas"
        ? PanelsTopLeft
        : kind === "template"
          ? LayoutTemplate
          : kind === "generation"
            ? Sparkles
            : FileText;
  return <Icon className={cn("size-3.5 shrink-0", className)} />;
}

export function ResourceLink({
  resource,
  children,
  className,
  onOpen,
}: {
  resource: InputResource;
  children: ReactNode;
  className?: string;
  onOpen?: () => void;
}) {
  const canvas = useCanvas();
  const file = resourceFile(resource.uri);
  if (file)
    return (
      <FileLink reference={resource.file ?? file} className={className} onOpen={onOpen}>
        {children}
      </FileLink>
    );
  const reference = canvasReference(resource.uri, canvas?.sessionId);
  const style = cn(
    "inline-flex min-w-0 max-w-full items-center gap-1.5 text-left text-primary outline-none hover:underline focus-visible:ring-2 focus-visible:ring-ring",
    className,
  );
  if (reference?.template)
    return (
      <TemplateReference resource={resource} reference={reference} className={style}>
        {children}
      </TemplateReference>
    );
  if (reference && reference.session !== canvas?.sessionId)
    return (
      <a
        className={style}
        title={resource.uri}
        href={`/canvases/${encodeURIComponent(reference.session)}?resource=${encodeURIComponent(resource.uri)}`}
        target="_blank"
        rel="noreferrer"
        onClick={onOpen}
      >
        {children}
      </a>
    );
  return (
    <button
      type="button"
      className={style}
      title={`${resource.name}\n${resource.uri}`}
      onClick={() => {
        canvas?.reveal?.(resource.uri);
        onOpen?.();
      }}
    >
      {children}
    </button>
  );
}
