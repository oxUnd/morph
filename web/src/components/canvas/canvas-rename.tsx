import { Check, PencilLine, TextCursorInput } from "lucide-react";
import { useRef, useState } from "react";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { useMessages } from "@/i18n";
import type { CanvasItem } from "@/lib/canvas";
import { canvasReferenceLabel } from "@/lib/canvas-creative";
import type { CanvasStore } from "@/lib/canvas-store";
import { CanvasMenu } from "./canvas-menu";

type Props = { store: CanvasStore; item: CanvasItem; disabled: boolean };

export function CanvasNameField({
  store,
  item,
  disabled,
  onClose,
}: Props & { onClose?: () => void }) {
  const t = useMessages();
  const field = useRef<HTMLInputElement>(null);
  const name = canvasReferenceLabel(item).slice(0, 200);
  function save(input: HTMLInputElement) {
    const title = input.value.trim();
    input.value = title || name;
    if (!disabled && title && title !== name) {
      const { document } = store.getSnapshot();
      store.edit(
        document.items.map((current) =>
          current.id === item.id && !current.locked ? { ...current, title } : current,
        ),
      );
    }
    onClose?.();
  }
  return (
    <div className="relative flex min-w-0 flex-1 items-center gap-1.5">
      <Input
        ref={field}
        key={name}
        aria-label={t("canvas.cardName")}
        title={name}
        autoComplete="off"
        density={onClose ? "compact" : "inline"}
        className={
          onClose
            ? "flex-1"
            : "h-7 flex-1 truncate rounded px-1 pr-6 text-xs font-medium enabled:hover:bg-accent focus:bg-background focus:outline-primary"
        }
        defaultValue={name}
        disabled={disabled}
        maxLength={200}
        onFocus={(event) => event.currentTarget.select()}
        onBlur={onClose ? undefined : (event) => save(event.currentTarget)}
        onKeyDown={(event) => {
          if (event.nativeEvent.isComposing) return;
          if (event.key !== "Enter" && event.key !== "Escape") return;
          event.stopPropagation();
          event.preventDefault();
          const input = event.currentTarget;
          if (event.key === "Escape") input.value = name;
          if (onClose) save(input);
          else input.blur();
        }}
      />
      {onClose ? (
        <Button
          type="button"
          size="icon-compact"
          aria-label={t("common.save")}
          disabled={disabled}
          onClick={() => {
            if (field.current) save(field.current);
          }}
        >
          <Check />
        </Button>
      ) : (
        !disabled && (
          <PencilLine className="pointer-events-none absolute right-1 size-3 text-muted-foreground" />
        )
      )}
    </div>
  );
}

export function CanvasRename({ store, item, disabled }: Props) {
  const t = useMessages();
  const [open, setOpen] = useState(false);
  return (
    <CanvasMenu
      label={t("manager.rename")}
      open={open && !disabled}
      onOpenChange={setOpen}
      trigger={
        <Button
          size="xs"
          variant="ghost"
          aria-label={t("manager.rename")}
          title={t("manager.rename")}
          disabled={disabled}
        >
          <TextCursorInput />
          <span className="hidden @min-[760px]/canvas:inline">{t("manager.rename")}</span>
        </Button>
      }
    >
      <div className="p-1">
        <CanvasNameField
          store={store}
          item={item}
          disabled={disabled}
          onClose={() => setOpen(false)}
        />
      </div>
    </CanvasMenu>
  );
}
