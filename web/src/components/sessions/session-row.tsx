import * as Popover from "@radix-ui/react-popover";
import { Link } from "@tanstack/react-router";
import { Ellipsis, Loader2, MessageSquare, Trash2 } from "lucide-react";
import { memo, useState } from "react";
import { ConversationTitle } from "@/components/chat/conversation-title";
import { Button } from "@/components/ui/button";
import { MenuAction } from "@/components/ui/menu-action";
import { PopoverContent } from "@/components/ui/popover";
import { useMessages } from "@/i18n";
import { cn, formatDateTime } from "@/lib/utils";

export const SessionRow = memo(function SessionRow({
  id,
  name,
  updatedAt,
  status,
  active,
  deleting,
  onDelete,
  onNavigate,
}: {
  id: string;
  name: string;
  updatedAt: number;
  status: string;
  active: boolean;
  deleting: boolean;
  onDelete: (id: string) => void;
  onNavigate?: () => void;
}) {
  const t = useMessages();
  const [confirming, setConfirming] = useState(false);
  const timestamp = formatDateTime(updatedAt);
  const actions = t("sessions.actions", { title: name });

  return (
    <div
      className={cn(
        "group flex items-center rounded-lg transition-colors",
        active
          ? "bg-sidebar-primary/[0.07] text-sidebar-primary dark:bg-sidebar-accent dark:text-sidebar-accent-foreground"
          : "text-sidebar-foreground hover:bg-sidebar-foreground/5 has-[[data-state=open]]:bg-sidebar-foreground/5",
      )}
    >
      <Link
        to="/sessions/$sessionId"
        params={{ sessionId: id }}
        onClick={onNavigate}
        title={[name, timestamp].filter(Boolean).join(" · ")}
        aria-current={active ? "page" : undefined}
        className="grid min-h-10 min-w-0 flex-1 grid-cols-[auto_1fr] content-center gap-x-2 rounded-lg py-2 pl-3 pr-1 text-sm focus-visible:-outline-offset-1 @max-[246px]/sidebar:gap-x-1.5 @max-[246px]/sidebar:pl-1.5 @max-[246px]/sidebar:pr-0 @max-[246px]/sidebar:text-detail @max-[214px]/sidebar:text-xs"
      >
        <MessageSquare
          aria-hidden="true"
          className={cn(
            "mt-0.5 size-4 @max-[246px]/sidebar:mt-0.75 @max-[246px]/sidebar:size-3.5",
            !active && "text-muted-foreground/75",
          )}
        />
        <span className="min-w-0">
          <span
            className={cn(
              "line-clamp-2 text-balance wrap-anywhere leading-5",
              active && "font-semibold",
            )}
          >
            {name}
          </span>
          {status && (
            <span className="mt-0.5 flex items-center gap-1.5 text-xs text-sidebar-primary">
              <span className="size-1.5 shrink-0 rounded-full bg-current" />
              {status}
            </span>
          )}
        </span>
      </Link>
      <Popover.Root onOpenChange={() => setConfirming(false)}>
        <Popover.Trigger asChild>
          <Button
            aria-label={actions}
            title={t("common.actions")}
            size="icon-compact"
            variant="ghost"
            className={cn(
              "mr-1.5 hover:bg-sidebar-primary/10 [&_svg]:size-4 @max-[246px]/sidebar:mr-0",
              !active &&
                "text-muted-foreground transition-opacity [@media(hover:hover)_and_(pointer:fine)]:opacity-0 group-hover:opacity-100 group-focus-within:opacity-100 data-[state=open]:opacity-100",
            )}
          >
            <Ellipsis />
          </Button>
        </Popover.Trigger>
        <PopoverContent align="end" aria-label={actions} className="w-64 p-2">
          {confirming ? (
            <div className="p-1">
              <p className="mb-3 line-clamp-3 wrap-anywhere text-sm font-medium">{name}</p>
              <div className="flex flex-wrap justify-end gap-1">
                <Button
                  size="sm"
                  variant="ghost"
                  ref={(button) => button?.focus()}
                  onClick={() => setConfirming(false)}
                >
                  {t("common.cancelDelete")}
                </Button>
                <Button
                  size="sm"
                  variant="destructive"
                  disabled={deleting}
                  onClick={() => onDelete(id)}
                >
                  {deleting && <Loader2 className="animate-spin" />}
                  {t("common.confirmDelete")}
                </Button>
              </div>
            </div>
          ) : (
            <>
              <div className="mb-1.5 border-b border-border px-2 pb-2">
                <ConversationTitle sessionId={id} title={name} heading="h2" />
                {timestamp && <p className="text-xs text-muted-foreground">{timestamp}</p>}
              </div>
              <MenuAction
                className="text-destructive hover:bg-destructive/10 hover:text-destructive"
                disabled={deleting}
                onClick={() => setConfirming(true)}
              >
                <Trash2 />
                {t("common.deleteChat")}
              </MenuAction>
            </>
          )}
        </PopoverContent>
      </Popover.Root>
    </div>
  );
});
