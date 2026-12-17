import { Clapperboard, Loader2 } from "lucide-react";
import {
  Component,
  createContext,
  lazy,
  type ReactNode,
  Suspense,
  useLayoutEffect,
  useRef,
} from "react";
import { CloseButton } from "@/components/ui/close-button";
import { msg, useMessages } from "@/i18n";
import { errorMessage } from "@/lib/api";
import type { CanvasFileItem } from "@/lib/canvas-creative";
import type { CutRequest } from "@/lib/canvas-cut";
import type { CanvasStore } from "@/lib/canvas-store";

export const OpenCut = createContext<((card: CanvasFileItem) => void) | undefined>(undefined);
const Editor = lazy(() => import("./canvas-video-editor"));
export interface CutProps {
  request: CutRequest;
  visible: boolean;
  store: CanvasStore;
  onClose: (id?: string) => void;
  closeRef: { current: (() => void) | null };
}
class EditorBoundary extends Component<{ children: ReactNode; close: () => void }> {
  state = { error: "" };
  static getDerivedStateFromError(error: unknown) {
    return { error: errorMessage(error) };
  }
  render() {
    if (!this.state.error) return this.props.children;
    return (
      <div className="flex gap-3 items-center p-4 text-sm">
        <span role="alert" className="flex-1">
          {msg("cut.failed")} {this.state.error}
        </span>
        <CloseButton aria-label={msg("cut.close")} onClick={this.props.close} />
      </div>
    );
  }
}
export function CanvasCut(props: Omit<CutProps, "closeRef">) {
  const t = useMessages();
  const closeRef = useRef<(() => void) | null>(null);
  const root = useRef<HTMLElement>(null);
  useLayoutEffect(() => {
    if (props.visible) root.current?.focus({ preventScroll: true });
  }, [props.visible]);
  function close() {
    if (closeRef.current) closeRef.current();
    else props.onClose();
  }
  return (
    <section
      ref={root}
      tabIndex={-1}
      aria-label={t("cut.title")}
      data-cut-editor
      data-canvas-control
      className="@container/editor absolute inset-0 z-50 flex min-h-0 min-w-0 flex-col overflow-hidden bg-background text-foreground outline-none"
      onKeyDown={(event) => {
        if (event.key !== "Escape" || event.nativeEvent.isComposing || event.defaultPrevented)
          return;
        if (document.fullscreenElement && root.current?.contains(document.fullscreenElement))
          return;
        event.stopPropagation();
        event.preventDefault();
        close();
      }}
    >
      <EditorBoundary close={() => props.onClose()}>
        <Suspense
          fallback={
            <div className="flex items-center p-4 gap-2 text-sm">
              <Clapperboard className="size-4" />
              <span className="flex-1">{t("cut.loading")}</span>
              <Loader2 className="size-4 animate-spin" />
              <CloseButton aria-label={t("cut.close")} onClick={close} />
            </div>
          }
        >
          <Editor {...props} closeRef={closeRef} />
        </Suspense>
      </EditorBoundary>
    </section>
  );
}
