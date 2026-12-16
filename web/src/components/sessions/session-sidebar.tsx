import { useMutation, useQuery, useQueryClient } from "@tanstack/react-query";
import { Link, useNavigate, useParams } from "@tanstack/react-router";
import {
  Check,
  Loader2,
  LogOut,
  MessageSquare,
  Moon,
  PanelLeftClose,
  Plus,
  ShieldCheck,
  Sun,
  Trash2,
  X,
} from "lucide-react";
import { type ReactNode, useState } from "react";
import { BrandLink } from "@/components/brand";
import { Button } from "@/components/ui/button";
import { Notice } from "@/components/ui/notice";
import { Skeleton } from "@/components/ui/skeleton";
import { useCurrentUser } from "@/hooks/use-current-user";
import { useSessionActivity, useSessionStreams } from "@/hooks/use-session-stream";
import { useMessages } from "@/i18n";
import { api, errorMessage } from "@/lib/api";
import { clearAuth, useAuth } from "@/lib/auth";
import { queryKeys } from "@/lib/query-keys";
import { useTheme } from "@/lib/theme";
import { cn, formatDateTime, formatSessionTitle } from "@/lib/utils";

function SessionRow({
  id,
  name,
  updatedAt,
  status,
  active,
  confirming,
  deleting,
  onAskDelete,
  onCancelDelete,
  onDelete,
  onNavigate,
}: {
  id: string;
  name: string;
  updatedAt: number;
  status: string;
  active: boolean;
  confirming: boolean;
  deleting: boolean;
  onAskDelete: () => void;
  onCancelDelete: () => void;
  onDelete: () => void;
  onNavigate?: () => void;
}) {
  const t = useMessages();

  return (
    <div className="group relative">
      <Link
        to="/sessions/$sessionId"
        params={{ sessionId: id }}
        onClick={onNavigate}
        className={cn(
          "flex min-h-[52px] items-start gap-2.5 rounded-lg px-2.5 py-2 pr-9 text-sm transition-colors focus-visible:-outline-offset-1",
          active
            ? "bg-sidebar-accent text-sidebar-accent-foreground "
            : "text-sidebar-foreground/80 hover:bg-sidebar-accent/60 hover:text-sidebar-foreground",
        )}
      >
        <MessageSquare
          className={cn(
            "mt-0.5 size-4 shrink-0",
            active ? "text-sidebar-primary" : "text-muted-foreground",
          )}
        />
        <span className="min-w-0 flex-1">
          <span className="block truncate font-medium leading-5">
            {name || t("common.untitledChat")}
          </span>
          <span className="mt-0.5 block truncate text-caption leading-4 text-muted-foreground">
            {status || formatDateTime(updatedAt)}
          </span>
        </span>
      </Link>
      <div className="absolute right-1.5 top-1/2 flex -translate-y-1/2 items-center gap-0.5 opacity-0 transition-opacity focus-within:opacity-100 group-hover:opacity-100">
        {confirming ? (
          <>
            <Button
              aria-label={t("common.confirmDelete")}
              className="text-destructive"
              disabled={deleting}
              size="icon-xs"
              variant="ghost"
              onClick={onDelete}
            >
              {deleting ? <Loader2 className="animate-spin" /> : <Check />}
            </Button>
            <Button
              aria-label={t("common.cancelDelete")}
              size="icon-xs"
              variant="ghost"
              onClick={onCancelDelete}
            >
              <X />
            </Button>
          </>
        ) : (
          <Button
            aria-label={t("common.deleteChat")}
            className="text-muted-foreground"
            size="icon-xs"
            variant="ghost"
            onClick={onAskDelete}
          >
            <Trash2 />
          </Button>
        )}
      </div>
    </div>
  );
}

export function SessionSidebar({
  onNavigate,
  onCollapse,
  chatToggle,
}: {
  onNavigate?: () => void;
  onCollapse?: () => void;
  chatToggle?: ReactNode;
}) {
  const t = useMessages();

  const activity = useSessionActivity();
  const streams = useSessionStreams();
  const auth = useAuth();
  const currentUser = useCurrentUser();
  const { theme, toggle } = useTheme();
  const queryClient = useQueryClient();
  const navigate = useNavigate();
  const params = useParams({ strict: false }) as { sessionId?: string };
  const [confirmingId, setConfirmingId] = useState<string | null>(null);

  const sessions = useQuery({
    queryKey: queryKeys.sessions,
    queryFn: () => api.listSessions(),
    staleTime: 10_000,
  });

  const create = useMutation({
    mutationFn: () => api.createSession(),
    onSuccess: (data) => {
      void queryClient.invalidateQueries({ queryKey: queryKeys.sessions });
      void navigate({
        to: "/sessions/$sessionId",
        params: { sessionId: data.id },
      });
      onNavigate?.();
    },
  });

  const remove = useMutation({
    mutationFn: (sessionId: string) => api.deleteSession(sessionId),
    onSuccess: (_data, sessionId) => {
      streams.forget(sessionId);
      setConfirmingId(null);
      void queryClient.invalidateQueries({ queryKey: queryKeys.sessions });
      if (params.sessionId === sessionId) {
        void navigate({ to: "/" });
      }
    },
  });

  const items = (sessions.data?.items ?? [])
    .slice()
    .sort((a, b) => (b.updated_at ?? 0) - (a.updated_at ?? 0));

  return (
    <aside
      id="session-sidebar"
      className="flex h-full w-full flex-col border-r border-sidebar-border bg-sidebar text-sidebar-foreground"
    >
      <div className="flex h-14 shrink-0 items-center justify-between px-4">
        <BrandLink onNavigate={onNavigate} />
        {onCollapse && (
          <Button
            aria-label={t("common.hideConversations")}
            aria-controls="session-sidebar"
            aria-expanded={true}
            title={t("common.hideConversations")}
            className="hidden md:inline-flex"
            size="icon-sm"
            variant="ghost"
            onClick={onCollapse}
          >
            <PanelLeftClose />
          </Button>
        )}
      </div>

      <div className="flex items-center gap-1 px-3 pb-1 pt-2">
        <Button
          className="min-w-0 flex-1 justify-start border-input bg-input-background shadow-none hover:bg-accent"
          disabled={create.isPending}
          variant="outline"
          onClick={() => create.mutate()}
        >
          <Plus />
          <span className="truncate">{t("common.newConversation")}</span>
        </Button>
        {chatToggle}
      </div>

      <div className="mt-3 flex min-h-0 flex-1 flex-col">
        <div className="px-4 pb-1 text-xs font-medium text-muted-foreground">
          {t("common.conversations")}
        </div>
        <nav className="min-h-0 flex-1 overflow-y-auto px-2 pb-3">
          {sessions.isPending ? (
            <div className="space-y-2 px-1 py-1">
              {[0, 1, 2, 3].map((index) => (
                <div key={index} className="flex items-center gap-2 px-2 py-2">
                  <Skeleton className="size-4 rounded" />
                  <div className="flex-1 space-y-1.5">
                    <Skeleton className="h-3 w-[75%]" />
                    <Skeleton className="h-2 w-[40%]" />
                  </div>
                </div>
              ))}
            </div>
          ) : sessions.isError ? (
            <div className="mx-1 rounded-lg border border-destructive/20 bg-destructive/5 p-3 text-xs text-muted-foreground">
              <div className="font-medium text-destructive">{t("common.couldNotLoadChats")}</div>
              <button
                className="mt-2 font-medium text-foreground underline-offset-4 hover:underline"
                type="button"
                onClick={() => void sessions.refetch()}
              >
                {t("common.retry")}
              </button>
            </div>
          ) : items.length === 0 ? (
            <div className="mx-1 rounded-lg border border-dashed border-sidebar-border px-3 py-5 text-center text-xs leading-5 text-muted-foreground">
              {t("common.noConversationsYet")}
              <br />
              {t("common.startOneAbove")}
            </div>
          ) : (
            <div className="space-y-0.5">
              {items.map((session) => (
                <SessionRow
                  key={session.id}
                  active={params.sessionId === session.id}
                  confirming={confirmingId === session.id}
                  deleting={remove.isPending && remove.variables === session.id}
                  id={session.id}
                  name={formatSessionTitle(session.name, session.title)}
                  status={
                    activity[session.id]?.waiting
                      ? t("chat.waitingForYou")
                      : activity[session.id]?.running
                        ? t("common.running")
                        : activity[session.id]?.unread
                          ? t("common.newResponse")
                          : ""
                  }
                  updatedAt={session.updated_at}
                  onAskDelete={() => setConfirmingId(session.id)}
                  onCancelDelete={() => setConfirmingId(null)}
                  onDelete={() => remove.mutate(session.id)}
                  onNavigate={onNavigate}
                />
              ))}
            </div>
          )}
        </nav>
      </div>

      {create.isError && (
        <Notice className="mx-3 mb-2">
          {create.error instanceof Error
            ? errorMessage(create.error)
            : t("common.couldNotCreateChat")}
        </Notice>
      )}
      {remove.isError && (
        <Notice className="mx-3 mb-2">
          {remove.error instanceof Error
            ? errorMessage(remove.error)
            : t("common.couldNotDeleteChat")}
        </Notice>
      )}

      <div className="shrink-0 border-t border-sidebar-border p-3">
        {currentUser.data?.role === "admin" && (
          <Button asChild variant="ghost" size="sm" className="mb-2 w-full justify-start">
            <Link to="/admin" onClick={onNavigate}>
              <ShieldCheck />
              {t("common.administration")}
            </Link>
          </Button>
        )}
        <div className="flex items-center gap-2 rounded-lg px-1 py-1">
          <Link
            to="/settings"
            onClick={onNavigate}
            title={t("common.settings")}
            aria-label={t("settings.account", { name: auth.username ?? t("common.operator") })}
            className="min-w-0 flex-1 rounded-md hover:underline"
          >
            <div className="truncate text-xs font-medium">
              {auth.username ?? t("common.operator")}
            </div>
            <div className="text-caption text-muted-foreground">{t("common.signedIn")}</div>
          </Link>
          <Button
            aria-label={theme === "dark" ? t("common.useLightTheme") : t("common.useDarkTheme")}
            size="icon-sm"
            variant="ghost"
            onClick={toggle}
          >
            {theme === "dark" ? <Sun /> : <Moon />}
          </Button>
          <Button
            aria-label={t("common.signOut")}
            size="icon-sm"
            variant="ghost"
            onClick={() => {
              void api.logout().finally(() => {
                queryClient.clear();
                clearAuth();
              });
            }}
          >
            <LogOut />
          </Button>
        </div>
      </div>
    </aside>
  );
}
