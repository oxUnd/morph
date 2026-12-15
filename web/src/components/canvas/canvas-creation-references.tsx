import { Check, FileText, FolderOpen, Loader2, Plus, Upload, X } from "lucide-react";
import { useState } from "react";
import { Button } from "@/components/ui/button";
import { useMessages } from "@/i18n";
import { type CanvasDocument, type CanvasItem, canvasOutputType } from "@/lib/canvas";
import { canvasBoardItems, canvasInputLabel } from "@/lib/canvas-creative";
import { CanvasMenu, CanvasMenuAction, CanvasMenuHeading } from "./canvas-menu";
import { outputIcons } from "./canvas-prompt";
import { ReferenceMeter, type ReferenceUsage } from "./canvas-reference-limits";

function referenceIcon(item: CanvasItem) {
  const type = canvasOutputType(item);
  return type === "file" ? FileText : outputIcons[type];
}

export function CanvasCreationReferences({
  inline = false,
  document,
  inputs,
  usage,
  uploading,
  onChange,
  onUpload,
  onFiles,
}: {
  inline?: boolean;
  document: CanvasDocument;
  inputs: CanvasItem[];
  usage: ReferenceUsage;
  uploading: boolean;
  onChange: (ids: string[]) => void;
  onUpload: () => void;
  onFiles: () => void;
}) {
  const t = useMessages();

  const [open, setOpen] = useState(false);
  const [showAll, setShowAll] = useState(false);
  const ids = new Set(inputs.map((item) => item.id));
  const choices = open ? canvasBoardItems(document).filter((item) => item.kind !== "frame") : [];
  const previewCount = 4;
  function toggle(id: string) {
    onChange(ids.has(id) ? [...ids].filter((current) => current !== id) : [...ids, id]);
  }
  const addLabel = uploading ? t("common.uploading") : t("canvas.addReferences");
  const add = (
    <CanvasMenu
      label={t("canvas.addReferences")}
      open={open}
      onOpenChange={setOpen}
      trigger={
        <Button
          size={inline ? "icon" : "compact"}
          type="button"
          variant={inline ? "ghost" : "secondary"}
          aria-label={addLabel}
          title={inline ? addLabel : undefined}
          className={
            inline
              ? "rounded-full bg-secondary text-muted-foreground hover:text-primary [&_svg]:size-5"
              : "gap-1.5"
          }
        >
          {uploading ? <Loader2 className="animate-spin" /> : <Plus />}
          {!inline && addLabel}
        </Button>
      }
    >
      <CanvasMenuAction icon={Upload} onClick={onUpload} disabled={uploading}>
        {t("common.uploadFiles")}
      </CanvasMenuAction>
      <CanvasMenuAction icon={FolderOpen} onClick={onFiles}>
        {t("common.sessionFiles")}
      </CanvasMenuAction>
      {choices.length > 0 && (
        <>
          <CanvasMenuHeading>{t("common.fromCanvas")}</CanvasMenuHeading>
          {choices.map((item) => {
            const Icon = referenceIcon(item);
            const label = canvasInputLabel(item);
            const selected = ids.has(item.id);
            return (
              <Button
                size="sm"
                key={item.id}
                type="button"
                variant="ghost"
                aria-pressed={selected}
                disabled={!selected && usage?.blocked(item)}
                onClick={() => toggle(item.id)}
                className="w-full justify-start gap-2 px-2 text-left aria-pressed:text-primary"
                title={label}
              >
                <Icon />
                <span className="min-w-0 flex-1 truncate">{label}</span>
                {selected && <Check />}
              </Button>
            );
          })}
        </>
      )}
    </CanvasMenu>
  );
  return (
    <div className={inline ? "contents" : "min-w-0 space-y-2"}>
      <ReferenceMeter usage={usage} action={add} />
      {inputs.length > 0 && (
        <fieldset
          aria-label={t("canvas.selectedCreationReferences")}
          className={
            inline
              ? "col-span-full row-start-1 flex max-h-28 min-w-0 flex-wrap gap-1.5 overflow-y-auto px-2 pt-1 pb-2"
              : "flex min-w-0 flex-wrap items-center gap-1.5"
          }
        >
          {(showAll ? inputs : inputs.slice(0, previewCount)).map((item) => {
            const Icon = referenceIcon(item);
            const label = canvasInputLabel(item);
            return (
              <span
                key={item.id}
                className="flex min-w-0 max-w-full items-center gap-1 rounded-md bg-accent pl-2 text-caption text-accent-foreground"
                title={label}
              >
                <Icon aria-hidden className="size-3.5 shrink-0" />
                <span className="max-w-36 truncate">{label}</span>
                <Button
                  type="button"
                  variant="ghost"
                  size="icon-xs"
                  aria-label={t("canvas.removeReference", { 0: label })}
                  onClick={() => toggle(item.id)}
                  className="hover:bg-primary/10"
                >
                  <X />
                </Button>
              </span>
            );
          })}
          {inputs.length > previewCount && (
            <Button
              size="xs"
              type="button"
              variant="ghost"
              aria-expanded={showAll}
              onClick={() => setShowAll(!showAll)}
            >
              {showAll
                ? t("common.showFewer")
                : t("canvas.moreCount", { count: inputs.length - previewCount })}
            </Button>
          )}
        </fieldset>
      )}
    </div>
  );
}
