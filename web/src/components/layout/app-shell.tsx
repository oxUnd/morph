import { Outlet } from "@tanstack/react-router";
import { Menu, PanelLeftOpen, X } from "lucide-react";
import { type CSSProperties, useRef, useState } from "react";
import { BrandLink } from "@/components/brand";
import { SessionStreamsProvider } from "@/components/sessions/session-streams-provider";
import { Button } from "@/components/ui/button";
import { PanelResizeHandle } from "@/components/ui/panel-resize-handle";
import { usePanelWidth } from "@/hooks/use-panel-width";
import { cn } from "@/lib/utils";
import { SessionSidebar } from "../sessions/session-sidebar";

export function AppShell() {
  const [open, setOpen] = useState(false);
  const [collapsed, setCollapsed] = useState(() => {
    try {
      return localStorage.getItem("morph.sidebar-collapsed") === "true";
    } catch {
      return false;
    }
  });
  const setSidebarCollapsed = (value: boolean) => {
    setCollapsed(value);
    try {
      localStorage.setItem("morph.sidebar-collapsed", String(value));
    } catch {
      /* Best-effort preference. */
    }
  };
  const container = useRef<HTMLDivElement>(null);
  const panel = usePanelWidth("sessions", container);

  return (
    <SessionStreamsProvider>
      <div
        ref={container}
        className="flex h-dvh overflow-hidden bg-background text-foreground"
        style={{ "--session-panel-width": `${collapsed ? 48 : panel.width}px` } as CSSProperties}
      >
        <div
          className={cn(
            "fixed inset-y-0 left-0 z-40 w-[220px] max-w-[85vw] shrink-0 md:w-[var(--session-panel-width)] md:max-w-none transition-transform duration-200 ease-out md:static md:translate-x-0",
            open ? "translate-x-0" : "-translate-x-full",
          )}
        >
          <div className={cn("relative h-full", collapsed && "md:hidden")}>
            <SessionSidebar
              onNavigate={() => setOpen(false)}
              onCollapse={() => setSidebarCollapsed(true)}
            />
            <PanelResizeHandle
              label="Resize conversations"
              controls="session-sidebar"
              edge="right"
              width={panel.width}
              min={panel.min}
              max={panel.max}
              onChange={panel.change}
              onCommit={panel.commit}
              onCancel={panel.cancel}
              onReset={panel.reset}
              className="hidden md:flex"
            />
          </div>
          {collapsed && (
            <div className="hidden h-full flex-col items-center border-r border-sidebar-border bg-sidebar pt-2.5 md:flex">
              <Button
                aria-label="Show conversations"
                aria-controls="session-sidebar"
                aria-expanded={false}
                title="Show conversations"
                size="icon-sm"
                variant="ghost"
                onClick={() => setSidebarCollapsed(false)}
              >
                <PanelLeftOpen />
              </Button>
            </div>
          )}
        </div>
        {open && (
          <button
            aria-label="Close navigation"
            className="fixed inset-0 z-30 bg-black/35 backdrop-blur-[1px] md:hidden"
            type="button"
            onClick={() => setOpen(false)}
          />
        )}
        <div className="flex min-w-0 flex-1 flex-col">
          <header className="flex h-14 shrink-0 items-center gap-3 border-b border-border/70 px-3 md:hidden">
            <Button
              aria-label="Open navigation"
              size="icon"
              variant="ghost"
              onClick={() => setOpen(true)}
            >
              <Menu />
            </Button>
            <BrandLink compact onNavigate={() => setOpen(false)} />

            {open && (
              <Button
                aria-label="Close navigation"
                size="icon"
                variant="ghost"
                onClick={() => setOpen(false)}
              >
                <X />
              </Button>
            )}
          </header>
          <main className="min-h-0 flex-1">
            <Outlet />
          </main>
        </div>
      </div>
    </SessionStreamsProvider>
  );
}
