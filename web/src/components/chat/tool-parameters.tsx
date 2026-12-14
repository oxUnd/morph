import * as Popover from "@radix-ui/react-popover";
import { Braces, X } from "lucide-react";
import { Fragment, useEffect, useRef, useState } from "react";
import { formatMaybeJson } from "@/lib/utils";

function ParameterLines({ text }: { text: string }) {
  const lines = text.split("\n");
  let offset = 0;
  return lines.map((line, index) => {
    const start = offset;
    offset += line.length + 1;
    const indent = line.length - line.trimStart().length;
    // Keep the actual spaces for selection. Only soft wraps need a hanging indent.
    const inset = `min(${indent}ch, 40%)`;
    return (
      <Fragment key={start}>
        {index > 0 && "\n"}
        <span
          className="inline-block w-full align-top break-all"
          style={{ paddingInlineStart: inset, textIndent: `calc(0px - ${inset})` }}
        >
          {line}
        </span>
      </Fragment>
    );
  });
}

export function ToolParameters({ tool, args }: { tool: string; args: unknown }) {
  const [mode, setMode] = useState<"closed" | "hover" | "pinned">("closed");
  const closeTimer = useRef<number | undefined>(undefined);
  const cancelClose = () => window.clearTimeout(closeTimer.current);
  useEffect(() => () => window.clearTimeout(closeTimer.current), []);
  function leave() {
    cancelClose();
    closeTimer.current = window.setTimeout(
      () => setMode((current) => (current === "hover" ? "closed" : current)),
      250,
    );
  }
  return (
    <Popover.Root
      open={mode !== "closed"}
      onOpenChange={(open) => setMode(open ? "pinned" : "closed")}
    >
      <Popover.Trigger asChild>
        <button
          type="button"
          aria-label="Tool call parameters"
          className="relative inline-flex size-5 shrink-0 items-center justify-center rounded text-muted-foreground hover:bg-accent hover:text-foreground focus-visible:outline-ring data-[state=open]:bg-primary/10 data-[state=open]:text-primary"
          onPointerEnter={(event) => {
            if (event.pointerType === "touch" || event.buttons) return;
            cancelClose();
            setMode((current) => (current === "closed" ? "hover" : current));
          }}
          onPointerLeave={leave}
          onClick={(event) => {
            event.preventDefault();
            cancelClose();
            setMode(mode === "pinned" ? "closed" : "pinned");
          }}
        >
          <Braces aria-hidden="true" className="size-3" />
        </button>
      </Popover.Trigger>
      <Popover.Portal>
        <Popover.Content
          aria-label={`${tool} parameters`}
          collisionPadding={12}
          sideOffset={4}
          align="start"
          onOpenAutoFocus={(event) => {
            if (mode === "hover") event.preventDefault();
          }}
          onCloseAutoFocus={(event) => {
            if (
              !(
                event.target instanceof HTMLElement && event.target.contains(document.activeElement)
              )
            )
              event.preventDefault();
          }}
          onPointerEnter={cancelClose}
          onPointerLeave={leave}
          onPointerDownCapture={() => {
            cancelClose();
            setMode("pinned");
          }}
          className="z-50 flex max-h-[min(60dvh,var(--radix-popover-content-available-height))] w-[min(30rem,calc(100vw-1.5rem))] flex-col overflow-hidden rounded-xl border border-border bg-popover text-popover-foreground shadow-lg"
        >
          <div className="flex shrink-0 items-center gap-2 border-b border-border px-3 py-2 text-xs">
            <Braces aria-hidden="true" className="size-4 shrink-0 text-primary" />
            <strong className="truncate">{tool} parameters</strong>
            <Popover.Close
              aria-label="Close parameters"
              className="ml-auto rounded p-1 hover:bg-muted"
            >
              <X className="size-4" />
            </Popover.Close>
          </div>
          <pre
            // biome-ignore lint/a11y/noNoninteractiveTabindex: Support keyboard scrolling for long arguments.
            tabIndex={0}
            className="tool-parameters min-h-0 select-text overflow-y-auto overscroll-contain whitespace-pre-wrap p-3 font-mono text-xs leading-5 [overflow-wrap:anywhere] [scrollbar-gutter:stable]"
          >
            {mode !== "closed" && (
              <ParameterLines text={formatMaybeJson(args) || "Parameters unavailable."} />
            )}
          </pre>
        </Popover.Content>
      </Popover.Portal>
    </Popover.Root>
  );
}
