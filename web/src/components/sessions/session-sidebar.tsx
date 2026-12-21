import { useMutation, useQueryClient } from "@tanstack/react-query";
import { Link, useNavigate, useParams } from "@tanstack/react-router";
import {
  ArrowUpRight,
  Loader2,
  LogOut,
  Moon,
  PanelLeftClose,
  Plus,
  Search,
  ShieldCheck,
  Sun,
  X,
} from "lucide-react";
import { type ReactNode, useEffect, useRef, useState } from "react";
import { BrandLink } from "@/components/brand";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { Notice } from "@/components/ui/notice";
import { Skeleton } from "@/components/ui/skeleton";
import { useCurrentUser } from "@/hooks/use-current-user";
import { sessionTime, useSessionList } from "@/hooks/use-session-list";
import { useSessionActivity, useSessionStreams } from "@/hooks/use-session-stream";
import { useMessages } from "@/i18n";
import { api, errorMessage } from "@/lib/api";
import { clearAuth, useAuth } from "@/lib/auth";
import { queryKeys } from "@/lib/query-keys";
import { useTheme } from "@/lib/theme";
import { formatSessionTitle } from "@/lib/utils";
import { SessionRow } from "./session-row";

function startOfDay(date: number, offset = 0) {
  const day = new Date(date);
  day.setDate(day.getDate() + offset);
  return day.setHours(0, 0, 0, 0);
}

function useToday() {
  const [today, setToday] = useState(() => startOfDay(Date.now()));
  useEffect(() => {
    const refresh = () => setToday(startOfDay(Date.now()));
    const timer = window.setTimeout(refresh, startOfDay(today, 1) - Date.now());
    window.addEventListener("focus", refresh);
    return () => {
      window.clearTimeout(timer);
      window.removeEventListener("focus", refresh);
    };
  }, [today]);
  return today;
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
  const [search, setSearch] = useState("");
  const [composing, setComposing] = useState(false);
  const [settled, setSettled] = useState("");
  const searchBox = useRef<HTMLInputElement>(null);
  const list = useRef<HTMLElement>(null);
  const today = useToday();
  const filter = search.trim();
  useEffect(() => {
    if (!filter || composing) return;
    const timer = window.setTimeout(() => setSettled(filter), 250);
    return () => window.clearTimeout(timer);
  }, [filter, composing]);
  // Switch keys immediately to cancel the previous request while typing.
  const sessions = useSessionList(filter, !filter || (!composing && filter === settled));

  const create = useMutation({
    mutationFn: () => api.createSession(),
    onSuccess: (data) => {
      changeSearch("");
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
    onSuccess: async (_data, sessionId) => {
      streams.forget(sessionId);
      await queryClient.invalidateQueries({ queryKey: queryKeys.sessions });
      if (params.sessionId === sessionId) {
        void navigate({ to: "/" });
      }
    },
  });

  const username = auth.username ?? t("common.operator");
  const themeLabel = theme === "dark" ? t("common.useLightTheme") : t("common.useDarkTheme");
  const items = (sessions.data ?? []).map((session) => ({
    id: session.id,
    name: formatSessionTitle(session.name, session.title),
    updatedAt: sessionTime(session),
  }));
  const yesterday = startOfDay(today, -1);
  const week = startOfDay(today, -6);
  function section(ms: number) {
    if (ms >= today) return t("sessions.today");
    if (ms >= yesterday) return t("sessions.yesterday");
    if (ms >= week) return t("common.last7Days");
    return t("sessions.earlier");
  }
  const changeSearch = (value: string) => {
    setSearch(value);
    if (value.trim() !== filter) setSettled("");
    if (list.current) list.current.scrollTop = 0;
  };

  return (
    <aside
      id="session-sidebar"
      className="@container/sidebar flex h-full w-full flex-col border-r border-sidebar-border bg-sidebar text-sidebar-foreground"
    >
      <div className="flex h-14 shrink-0 items-center gap-1 pr-2 pl-3.5 @max-[222px]/sidebar:gap-0">
        <div className="mr-auto flex">
          <BrandLink onNavigate={onNavigate} />
        </div>
        {chatToggle}
        {onCollapse && (
          <Button
            aria-label={t("common.hideConversations")}
            aria-controls="session-sidebar"
            aria-expanded={true}
            title={t("common.hideConversations")}
            className="hidden md:inline-flex [&_svg]:size-4"
            size="icon-sm"
            variant="ghost"
            onClick={onCollapse}
          >
            <PanelLeftClose />
          </Button>
        )}
      </div>

      <div className="flex shrink-0 flex-col gap-3 px-3 pt-1 pb-3">
        <Button
          size="lg"
          className="w-full rounded-lg px-2 text-reading font-semibold shadow-none [&_svg]:size-5"
          disabled={create.isPending}
          onClick={() => create.mutate()}
        >
          {create.isPending ? <Loader2 className="animate-spin" /> : <Plus />}
          {t("common.newConversation")}
        </Button>
        <div className="relative">
          <Search className="pointer-events-none absolute top-1/2 left-3 size-4 -translate-y-1/2 text-muted-foreground" />
          <Input
            ref={searchBox}
            type="search"
            aria-label={t("sessions.search")}
            placeholder={t("sessions.search")}
            className="h-9 rounded-lg border-sidebar-foreground/15 bg-card/60 pr-8 pl-9 shadow-none placeholder-shown:pr-2 focus-visible:bg-card @max-[222px]/sidebar:text-detail [&::-webkit-search-cancel-button]:hidden"
            value={search}
            onCompositionStart={() => setComposing(true)}
            onCompositionEnd={() => setComposing(false)}
            onChange={(event) => changeSearch(event.target.value)}
            onKeyDown={(event) => {
              if (event.key === "Escape" && !event.nativeEvent.isComposing && search) {
                event.preventDefault();
                event.stopPropagation();
                changeSearch("");
              }
            }}
          />
          {search && (
            <Button
              aria-label={t("sessions.clearSearch")}
              size="icon-sm"
              variant="ghost"
              className="absolute top-1/2 right-0.5 -translate-y-1/2 text-muted-foreground"
              onClick={() => {
                changeSearch("");
                searchBox.current?.focus();
              }}
            >
              <X />
            </Button>
          )}
        </div>
      </div>

      <nav
        ref={list}
        aria-label={t("common.conversations")}
        className="min-h-0 flex-1 overflow-y-auto px-2 pb-3 @max-[246px]/sidebar:px-1.5"
      >
        {sessions.isPending ? (
          <div className="space-y-6 px-3 py-3">
            {[0, 1, 2, 3].map((index) => (
              <Skeleton key={index} className="h-3.5 w-4/5" />
            ))}
          </div>
        ) : sessions.isError && !sessions.data ? (
          <div className="px-3 py-4 text-sm text-muted-foreground">
            <p>{t("common.couldNotLoadChats")}</p>
            <Button
              variant="outline"
              size="sm"
              className="mt-2"
              onClick={() => void sessions.refetch()}
            >
              {t("common.retry")}
            </Button>
          </div>
        ) : items.length === 0 ? (
          <div
            role="status"
            className="px-3 py-5 text-center text-sm leading-5 text-muted-foreground"
          >
            {filter ? t("sessions.noMatches") : t("common.noConversationsYet")}
            {!filter && <p>{t("common.startOneAbove")}</p>}
          </div>
        ) : (
          items.map(({ id, name, updatedAt }, index) => {
            const group = section(updatedAt);
            const state = activity[id];
            return (
              <div key={id}>
                {(index === 0 || group !== section(items[index - 1].updatedAt)) && (
                  <h2 className="px-1.5 pt-3 pb-2 text-xs font-medium text-muted-foreground">
                    {group}
                  </h2>
                )}
                <SessionRow
                  active={params.sessionId === id}
                  deleting={remove.isPending && remove.variables === id}
                  id={id}
                  name={name}
                  status={
                    state?.waiting
                      ? t("chat.waitingForYou")
                      : state?.running
                        ? t("common.running")
                        : state?.unread
                          ? t("common.newResponse")
                          : ""
                  }
                  updatedAt={updatedAt}
                  onDelete={remove.mutate}
                  onNavigate={onNavigate}
                />
              </div>
            );
          })
        )}
        {sessions.hasNextPage && (
          <Button
            className="mt-2 w-full text-muted-foreground"
            variant="ghost"
            size="sm"
            disabled={sessions.isFetching}
            onClick={() => void sessions.fetchNextPage()}
          >
            {sessions.isFetchingNextPage && <Loader2 className="animate-spin" />}
            {sessions.isFetchNextPageError ? t("common.retry") : t("common.loadMore")}
          </Button>
        )}
      </nav>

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

      <div className="mx-3 shrink-0 border-t border-sidebar-border py-2">
        {currentUser.data?.role === "admin" && (
          <Button asChild variant="ghost" className="mb-1 w-full justify-start gap-2.5 px-2">
            <Link to="/admin" onClick={onNavigate}>
              <ShieldCheck />
              {t("common.administration")}
              <ArrowUpRight className="ml-auto text-muted-foreground" />
            </Link>
          </Button>
        )}
        <div className="flex items-center gap-1">
          <Link
            to="/settings"
            onClick={onNavigate}
            title={t("common.settings")}
            aria-label={t("settings.account", { name: username })}
            className="flex min-w-0 flex-1 items-center gap-2.5 rounded-lg p-1.5 hover:bg-sidebar-foreground/5"
          >
            <span
              aria-hidden
              className="flex size-7 shrink-0 items-center justify-center rounded-full bg-sidebar-primary/10 text-sm font-medium text-sidebar-primary"
            >
              {Array.from(username)[0]?.toUpperCase()}
            </span>
            <span className="truncate text-sm font-medium">{username}</span>
          </Link>
          <Button
            aria-label={themeLabel}
            title={themeLabel}
            size="icon-sm"
            variant="ghost"
            className="[&_svg]:size-4"
            onClick={toggle}
          >
            {theme === "dark" ? <Sun /> : <Moon />}
          </Button>
          <Button
            aria-label={t("common.signOut")}
            title={t("common.signOut")}
            size="icon-sm"
            className="[&_svg]:size-4"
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
