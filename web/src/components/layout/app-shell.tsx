import { Outlet } from "@tanstack/react-router";
import { Menu, PanelLeftOpen } from "lucide-react";
import { type CSSProperties, useRef, useState } from "react";
import { BrandLink } from "@/components/brand";
import { UploadCenter } from "@/components/files/upload-center";
import { SessionStreamsProvider } from "@/components/sessions/session-streams-provider";
import { Button } from "@/components/ui/button";
import { CloseButton } from "@/components/ui/close-button";
import { PanelResizeHandle } from "@/components/ui/panel-resize-handle";
import { usePanelPreference } from "@/hooks/use-panel-preference";
import {
  ChatToggleTargetContext,
  usePanelWidth,
  type WorkspacePanes,
  WorkspacePanesContext,
} from "@/hooks/use-panel-width";
import { useMessages } from "@/i18n";
import { cn } from "@/lib/utils";
import { SessionSidebar } from "../sessions/session-sidebar";

export function AppShell() {
  const t = useMessages();

  const [open, setOpen] = useState(false);
  const [collapsed, setSidebarCollapsed] = usePanelPreference("morph.sidebar-collapsed");
  const container = useRef<HTMLDivElement>(null);
  const [panes, setPanes] = useState<WorkspacePanes | null>(null);
  const panel = usePanelWidth("sessions", container, panes);
  const [chatTarget, setChatTarget] = useState<HTMLDivElement | null>(null);
  const chatToggle = (
    <div
      ref={setChatTarget}
      className={cn(
        "hidden empty:hidden",
        panes?.files ? "lg:flex" : "md:flex",
        !collapsed && "mr-1",
      )}
    />
  );

  return (
    <SessionStreamsProvider>
      <div
        ref={container}
        className="flex h-dvh overflow-hidden bg-background text-foreground"
        style={{ "--session-panel-width": `${collapsed ? 48 : panel.width}px` } as CSSProperties}
      >
        <div
          className={cn(
            "fixed inset-y-0 left-0 z-40 w-[220px] max-w-[85vw] shrink-0 md:w-[var(--session-panel-width)] md:max-w-none transition-[translate,visibility] duration-200 ease-out md:static md:visible md:translate-x-0",
            open ? "translate-x-0" : "invisible -translate-x-full",
          )}
        >
          <div className={cn("relative h-full", collapsed && "md:hidden")}>
            <SessionSidebar
              onNavigate={() => setOpen(false)}
              onCollapse={() => setSidebarCollapsed(true)}
              chatToggle={!collapsed && chatToggle}
            />
            <PanelResizeHandle
              label={t("common.resizeConversations")}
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
            <div className="hidden h-full flex-col items-center gap-1 border-r border-sidebar-border bg-sidebar pt-2.5 md:flex">
              <Button
                aria-label={t("common.showConversations")}
                aria-controls="session-sidebar"
                aria-expanded={false}
                title={t("common.showConversations")}
                size="icon-sm"
                variant="ghost"
                onClick={() => setSidebarCollapsed(false)}
              >
                <PanelLeftOpen />
              </Button>
              {chatToggle}
            </div>
          )}
        </div>
        {open && (
          <button
            aria-label={t("common.closeNavigation")}
            className="fixed inset-0 z-30 bg-black/35 backdrop-blur-[1px] md:hidden"
            type="button"
            onClick={() => setOpen(false)}
          />
        )}
        <div className="flex min-w-0 flex-1 flex-col">
          <header className="flex h-14 shrink-0 items-center gap-3 border-b border-border/70 px-3 md:hidden">
            <Button
              aria-label={t("common.openNavigation")}
              size="icon"
              variant="ghost"
              onClick={() => setOpen(true)}
            >
              <Menu />
            </Button>
            <BrandLink compact onNavigate={() => setOpen(false)} />

            {open && (
              <CloseButton
                aria-label={t("common.closeNavigation")}
                size="icon"
                onClick={() => setOpen(false)}
              />
            )}
          </header>
          <main className="min-h-0 flex-1">
            <WorkspacePanesContext value={setPanes}>
              <ChatToggleTargetContext value={chatTarget}>
                <Outlet />
              </ChatToggleTargetContext>
            </WorkspacePanesContext>
          </main>
        </div>
      </div>
      <UploadCenter />
    </SessionStreamsProvider>
  );
}
