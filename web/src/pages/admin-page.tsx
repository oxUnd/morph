import { useInfiniteQuery, useMutation, useQueryClient } from "@tanstack/react-query";
import { Link } from "@tanstack/react-router";
import { Check, Copy, RefreshCw, ShieldCheck } from "lucide-react";
import { type FormEvent, useState } from "react";
import { TokenUsagePanel } from "@/components/admin/token-usage";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { NativeSelect } from "@/components/ui/native-select";
import { Skeleton } from "@/components/ui/skeleton";
import { Textarea } from "@/components/ui/textarea";
import { useCurrentUser } from "@/hooks/use-current-user";
import { locale, msg, useMessages, valueLabel } from "@/i18n";
import { api, errorMessage } from "@/lib/api";
import type { Invitation, ManagedUser } from "@/types/admin";

const cellStyle = "px-4 py-3 text-left align-middle";
const date = (value: number | null) =>
  value ? new Date(value * 1000).toLocaleString(locale()) : msg("common.never");

function Feedback({ error }: { error: unknown }) {
  return error ? (
    <p role="alert" className="my-3 text-sm text-destructive">
      {errorMessage(error)}
    </p>
  ) : null;
}

function UserRow({
  user,
  busy,
  onSave,
}: {
  user: ManagedUser;
  busy: boolean;
  onSave: (role: ManagedUser["role"], disabled: boolean) => void;
}) {
  const t = useMessages();

  const [role, setRole] = useState(user.role);
  const [disabled, setDisabled] = useState(user.disabled);
  const changed = role !== user.role || disabled !== user.disabled;
  return (
    <tr className="border-t border-border">
      <td className={cellStyle}>
        <span className="block font-medium">{user.username}</span>
        <span className="mt-1 block font-mono text-caption text-muted-foreground">
          {user.user_id}
        </span>
      </td>
      <td className={cellStyle}>
        <NativeSelect
          aria-label={t("admin.roleFor", { 0: user.username })}
          value={role}
          disabled={busy}
          onChange={(event) => setRole(event.target.value as ManagedUser["role"])}
        >
          <option value="user">{t("common.user")}</option>
          <option value="admin">{t("common.administrator")}</option>
        </NativeSelect>
      </td>
      <td className={cellStyle}>
        <NativeSelect
          aria-label={t("admin.statusFor", { 0: user.username })}
          value={disabled ? "disabled" : "enabled"}
          disabled={busy}
          onChange={(event) => setDisabled(event.target.value === "disabled")}
        >
          <option value="enabled">{t("common.enabled")}</option>
          <option value="disabled">{t("common.disabled")}</option>
        </NativeSelect>
      </td>
      <td className={`${cellStyle} whitespace-nowrap text-xs text-muted-foreground`}>
        {date(user.created_at)}
      </td>
      <td className={cellStyle}>
        <Button
          size="sm"
          variant="outline"
          disabled={busy || !changed}
          onClick={() => onSave(role, disabled)}
        >
          {t("common.save")}
        </Button>
      </td>
    </tr>
  );
}

function UsersPanel() {
  const t = useMessages();

  const client = useQueryClient();
  const query = useInfiniteQuery({
    queryKey: ["admin-users"],
    queryFn: ({ pageParam }) => api.adminUsers(pageParam),
    initialPageParam: 0,
    getNextPageParam: (page) => (page.has_more ? page.offset + page.limit : undefined),
  });
  const mutation = useMutation({
    mutationFn: ({
      id,
      role,
      disabled,
    }: {
      id: string;
      role: ManagedUser["role"];
      disabled: boolean;
    }) => api.updateUser(id, { role, disabled }),
    onSuccess: async () => {
      await Promise.all([
        client.invalidateQueries({ queryKey: ["admin-users"] }),
        client.invalidateQueries({ queryKey: ["me"] }),
      ]);
    },
  });
  return (
    <section aria-label={t("admin.userManagement")}>
      <div className="mb-4 flex items-start justify-between gap-4">
        <div>
          <h2 className="text-base font-medium">{t("common.users")}</h2>
          <p className="mt-1 text-sm text-muted-foreground">
            {t("admin.manageAccountAccessAndAdministratorRoles")}
          </p>
        </div>
        <Button
          size="sm"
          variant="outline"
          disabled={query.isFetching}
          onClick={() => void query.refetch()}
        >
          <RefreshCw />
          {t("common.refresh")}
        </Button>
      </div>
      <Feedback error={mutation.error || query.error} />
      {mutation.isSuccess && (
        <p role="status" className="mb-3 text-sm text-muted-foreground">
          {t("common.userUpdated")}
        </p>
      )}
      {query.isPending ? (
        <Skeleton className="h-40" />
      ) : (
        <div className="overflow-x-auto rounded-lg border border-border">
          <table className="w-full text-sm">
            <thead className="bg-muted/40 text-xs text-muted-foreground">
              <tr>
                {[
                  t("common.account"),
                  t("common.role"),
                  t("common.status"),
                  t("common.created"),
                  t("common.actions"),
                ].map((heading) => (
                  <th key={heading} className={cellStyle} scope="col">
                    {heading}
                  </th>
                ))}
              </tr>
            </thead>
            <tbody>
              {query.data?.pages
                .flatMap((page) => page.items)
                .map((user) => (
                  <UserRow
                    key={`${user.user_id}:${user.role}:${user.disabled}`}
                    user={user}
                    busy={mutation.isPending}
                    onSave={(role, disabled) =>
                      mutation.mutate({ id: user.user_id, role, disabled })
                    }
                  />
                ))}
            </tbody>
          </table>
        </div>
      )}
      {query.hasNextPage && (
        <Button
          className="mt-4"
          variant="outline"
          disabled={query.isFetchingNextPage}
          onClick={() => void query.fetchNextPage()}
        >
          {t("admin.loadMoreUsers")}
        </Button>
      )}
    </section>
  );
}

function InvitationUses({ invitation }: { invitation: Invitation }) {
  const t = useMessages();

  const query = useInfiniteQuery({
    queryKey: ["invitation-uses", invitation.id],
    queryFn: ({ pageParam }) => api.invitationUses(invitation.id, pageParam),
    initialPageParam: 0,
    getNextPageParam: (page) => (page.has_more ? page.offset + page.limit : undefined),
  });
  return (
    <div className="border-t border-border bg-muted/20 px-4 py-4">
      <h3 className="text-sm font-medium">
        {t("admin.registrationsWith")} {invitation.code_hint}
      </h3>
      <Feedback error={query.error} />
      {query.isPending ? (
        <Skeleton className="mt-3 h-12" />
      ) : query.data?.pages[0]?.items.length === 0 ? (
        <p className="mt-2 text-sm text-muted-foreground">{t("admin.noRegistrationsYet")}</p>
      ) : (
        <ul className="mt-2 divide-y divide-border">
          {query.data?.pages
            .flatMap((page) => page.items)
            .map((use) => (
              <li key={use.user_id} className="flex flex-wrap justify-between gap-2 py-2 text-sm">
                <span>{use.username}</span>
                <span className="text-xs text-muted-foreground">{date(use.used_at)}</span>
              </li>
            ))}
        </ul>
      )}
      {query.hasNextPage && (
        <Button
          className="mt-3"
          size="sm"
          variant="outline"
          disabled={query.isFetchingNextPage}
          onClick={() => void query.fetchNextPage()}
        >
          {t("admin.loadMoreRegistrations")}
        </Button>
      )}
    </div>
  );
}

function InvitationsPanel() {
  const t = useMessages();

  const client = useQueryClient();
  const [count, setCount] = useState("1");
  const [uses, setUses] = useState("1");
  const [days, setDays] = useState("7");
  const [label, setLabel] = useState("");
  const [created, setCreated] = useState<(Invitation & { code: string })[]>([]);
  const [copied, setCopied] = useState(false);
  const [copyError, setCopyError] = useState("");
  const [expanded, setExpanded] = useState<string | null>(null);
  const query = useInfiniteQuery({
    queryKey: ["admin-invitations"],
    queryFn: ({ pageParam }) => api.invitations(pageParam),
    initialPageParam: 0,
    getNextPageParam: (page) => (page.has_more ? page.offset + page.limit : undefined),
  });
  const create = useMutation({
    mutationFn: () =>
      api.createInvitations({
        count: Number(count),
        max_uses: Number(uses),
        label: label.trim(),
        expires_at: days === "0" ? null : Math.floor(Date.now() / 1000) + Number(days) * 86400,
      }),
    onSuccess: (data) => {
      setCreated(data.items);
      setCopied(false);
      setCopyError("");
      void client.invalidateQueries({ queryKey: ["admin-invitations"] });
    },
  });
  const toggle = useMutation({
    mutationFn: (invitation: Invitation) =>
      api.setInvitationEnabled(invitation.id, !invitation.enabled),
    onSuccess: () => client.invalidateQueries({ queryKey: ["admin-invitations"] }),
  });
  function generate(event: FormEvent) {
    event.preventDefault();
    create.mutate();
  }
  return (
    <section aria-label={t("admin.invitationManagement")}>
      <div className="mb-4 flex items-start justify-between gap-4">
        <div>
          <h2 className="text-base font-medium">{t("common.invitations")}</h2>
          <p className="mt-1 text-sm text-muted-foreground">
            {t("admin.generateRegistrationCodesAndReviewHowTheyAre")}
          </p>
        </div>
        <Button
          size="sm"
          variant="outline"
          disabled={query.isFetching}
          onClick={() => void query.refetch()}
        >
          <RefreshCw />
          {t("common.refresh")}
        </Button>
      </div>
      <form
        onSubmit={generate}
        className="mb-6 flex flex-wrap items-end gap-3 rounded-lg border border-border p-4"
      >
        <label
          className="min-w-[180px] flex-1 space-y-1.5 text-xs font-medium"
          htmlFor="invite-label"
        >
          <span>{t("common.label")}</span>
          <Input
            id="invite-label"
            placeholder={t("common.optionalNote")}
            maxLength={120}
            value={label}
            onChange={(event) => setLabel(event.target.value)}
          />
        </label>
        <label className="space-y-1.5 text-xs font-medium" htmlFor="invite-count">
          <span>{t("common.codes")}</span>
          <Input
            className="w-20"
            id="invite-count"
            type="number"
            min="1"
            max="100"
            required
            value={count}
            onChange={(event) => setCount(event.target.value)}
          />
        </label>
        <label className="space-y-1.5 text-xs font-medium" htmlFor="invite-uses">
          <span>{t("common.usesPerCode")}</span>
          <Input
            className="w-24"
            id="invite-uses"
            type="number"
            min="1"
            max="1000"
            required
            value={uses}
            onChange={(event) => setUses(event.target.value)}
          />
        </label>
        <label className="flex flex-col gap-1.5 text-xs font-medium" htmlFor="invite-expiry">
          <span>{t("common.expiresIn")}</span>
          <NativeSelect
            id="invite-expiry"
            value={days}
            onChange={(event) => setDays(event.target.value)}
          >
            <option value="1">{t("common.1Day")}</option>
            <option value="7">{t("common.7Days")}</option>
            <option value="30">{t("common.30Days")}</option>
            <option value="0">{t("common.never")}</option>
          </NativeSelect>
        </label>
        <Button type="submit" disabled={create.isPending || created.length > 0}>
          {create.isPending ? t("common.generating") : t("admin.generateCodes")}
        </Button>
      </form>
      <Feedback error={create.error || toggle.error || query.error || copyError} />
      {created.length > 0 && (
        <div className="mb-6 rounded-lg border border-border bg-muted/30 p-4">
          <h3 className="text-sm font-medium">{t("admin.saveYourInvitationCodes")}</h3>
          <p className="mt-1 text-sm text-muted-foreground">
            {t("admin.fullCodesAreShownOnceCopyThemBefore")}
          </p>
          <Textarea
            aria-label={t("admin.generatedInvitationCodes")}
            readOnly
            className="mt-3 font-mono text-xs"
            rows={Math.min(created.length + 1, 7)}
            value={created.map((item) => item.code).join("\n")}
          />
          <div className="mt-3 flex gap-2">
            <Button
              size="sm"
              variant="outline"
              onClick={async () => {
                try {
                  await navigator.clipboard.writeText(created.map((item) => item.code).join("\n"));
                  setCopied(true);
                  setCopyError("");
                } catch {
                  setCopyError(t("admin.couldNotCopyCodesSelectAndCopyThem"));
                }
              }}
            >
              {copied ? <Check /> : <Copy />}
              {copied ? t("common.copied") : t("common.copyCodes")}
            </Button>
            <Button size="sm" variant="ghost" onClick={() => setCreated([])}>
              {t("common.done")}
            </Button>
          </div>
        </div>
      )}
      {query.isPending ? (
        <Skeleton className="h-40" />
      ) : !query.data?.pages.some((page) => page.items.length) ? (
        <p className="rounded-lg border border-dashed border-border p-6 text-sm text-muted-foreground">
          {t("admin.noInvitationCodesYetGenerateOneAboveTo")}
        </p>
      ) : (
        <div className="divide-y divide-border overflow-hidden rounded-lg border border-border">
          {query.data?.pages
            .flatMap((page) => page.items)
            .map((invitation) => (
              <div key={invitation.id}>
                <div className="flex flex-wrap items-center gap-3 px-4 py-3">
                  <div className="min-w-[180px] flex-1">
                    <span className="font-mono text-sm">{invitation.code_hint}</span>
                    {invitation.label && (
                      <p className="mt-1 break-all text-xs text-muted-foreground">
                        {invitation.label}
                      </p>
                    )}
                    <p className="mt-1 text-xs text-muted-foreground">
                      {t("common.expires")} {date(invitation.expires_at)}
                    </p>
                  </div>
                  <span className="text-xs capitalize">{valueLabel(invitation.status)}</span>
                  <button
                    type="button"
                    className="text-sm text-primary underline underline-offset-4"
                    aria-expanded={expanded === invitation.id}
                    onClick={() => setExpanded(expanded === invitation.id ? null : invitation.id)}
                  >
                    {invitation.uses} / {invitation.max_uses} {t("common.used")}
                  </button>
                  <Button
                    size="sm"
                    variant="outline"
                    disabled={toggle.isPending}
                    onClick={() => toggle.mutate(invitation)}
                  >
                    {invitation.enabled ? t("common.disable") : t("common.enable")}
                  </Button>
                </div>
                {expanded === invitation.id && <InvitationUses invitation={invitation} />}
              </div>
            ))}
        </div>
      )}
      {query.hasNextPage && (
        <Button
          className="mt-4"
          variant="outline"
          disabled={query.isFetchingNextPage}
          onClick={() => void query.fetchNextPage()}
        >
          {t("admin.loadMoreInvitations")}
        </Button>
      )}
    </section>
  );
}

export function AdminPage() {
  const t = useMessages();

  const user = useCurrentUser();
  const [tab, setTab] = useState<"usage" | "users" | "invitations">("usage");
  if (user.isPending)
    return (
      <div role="status" className="p-8 text-sm text-muted-foreground">
        {t("admin.checkingAdministratorAccess")}
      </div>
    );
  if (user.isError)
    return (
      <div className="p-8">
        <Feedback error={user.error} />
        <Button variant="outline" onClick={() => void user.refetch()}>
          {t("common.retry")}
        </Button>
      </div>
    );
  if (user.data?.role !== "admin")
    return (
      <div className="p-8">
        <h1 className="text-lg font-medium">{t("admin.administratorAccessRequired")}</h1>
        <p className="mt-2 text-sm text-muted-foreground">
          {t("admin.yourAccountDoesNotHavePermissionToOpen")}
        </p>
        <Button className="mt-4" asChild variant="outline">
          <Link to="/">{t("admin.backToConversations")}</Link>
        </Button>
      </div>
    );
  return (
    <div className="h-full overflow-y-auto">
      <div className="mx-auto w-full max-w-[1120px] px-5 py-8 sm:px-10">
        <header className="mb-6">
          <h1 className="flex items-center gap-2 text-xl font-medium">
            <ShieldCheck className="size-5 text-muted-foreground" />
            {t("common.administration")}
          </h1>
          <p className="mt-2 text-sm text-muted-foreground">
            {t("admin.reviewTokenUsageManageUsersAndInvitationOnly")}
          </p>
        </header>
        <nav
          aria-label={t("admin.administrationSections")}
          className="mb-7 flex gap-2 border-b border-border pb-3"
        >
          <Button
            variant={tab === "usage" ? "secondary" : "ghost"}
            aria-pressed={tab === "usage"}
            onClick={() => setTab("usage")}
          >
            {t("common.usage")}
          </Button>
          <Button
            variant={tab === "users" ? "secondary" : "ghost"}
            aria-pressed={tab === "users"}
            onClick={() => setTab("users")}
          >
            {t("common.users")}
          </Button>
          <Button
            variant={tab === "invitations" ? "secondary" : "ghost"}
            aria-pressed={tab === "invitations"}
            onClick={() => setTab("invitations")}
          >
            {t("common.invitations")}
          </Button>
        </nav>
        {tab === "usage" ? (
          <TokenUsagePanel />
        ) : tab === "users" ? (
          <UsersPanel />
        ) : (
          <InvitationsPanel />
        )}
      </div>
    </div>
  );
}
