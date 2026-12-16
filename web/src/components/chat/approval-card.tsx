import { Infinity as InfinityIcon, Loader2, ShieldAlert, ShieldCheck, X } from "lucide-react";
import { useState } from "react";
import { Badge } from "@/components/ui/badge";
import { Button } from "@/components/ui/button";
import { CodeBlock } from "@/components/ui/code-block";
import { Notice } from "@/components/ui/notice";
import { useMessages, valueLabel } from "@/i18n";
import { errorMessage } from "@/lib/api";
import {
  type ActionRequest,
  type ApprovalDecision,
  buildApprovalAction,
  interactionLabel,
} from "@/lib/interactions";
import type { PendingInteraction } from "@/lib/stream-reducer";
import { formatMaybeJson } from "@/lib/utils";
import { InteractionCard } from "./interaction-card";

type ApprovalInteraction = Extract<PendingInteraction, { kind: "approval" }>;

function Field({ label, value }: { label: string; value: string }) {
  if (!value) return null;
  return (
    <div className="min-w-0">
      <dt className="text-caption font-medium  text-muted-foreground">{label}</dt>
      <dd className="mt-0.5 break-words text-xs text-foreground/90">{value}</dd>
    </div>
  );
}

export function ApprovalCard({
  interaction,
  busy,
  onSubmit,
}: {
  interaction: ApprovalInteraction;
  busy: boolean;
  onSubmit: (action: ActionRequest) => Promise<void>;
}) {
  const t = useMessages();

  const [error, setError] = useState<string | null>(null);
  const operationData = interaction.variant === "operation" ? interaction.data : null;
  const toolData = interaction.variant === "tool" ? interaction.data : null;
  const isOperation = operationData !== null;

  async function decide(decision: ApprovalDecision) {
    if (busy) return;
    setError(null);
    try {
      await onSubmit(buildApprovalAction(decision, interaction.id));
    } catch (submitError) {
      setError(errorMessage(submitError));
    }
  }

  const argsText = toolData ? formatMaybeJson(toolData.args) : "";

  return (
    <InteractionCard
      tone="warning"
      icon={ShieldAlert}
      label={isOperation ? t("chat.operationApproval") : t("common.toolApproval")}
      badges={
        <Badge variant="warning">
          {isOperation ? t("common.systemAccess") : t("chat.permissionRequired")}
        </Badge>
      }
      prompt={
        <>
          <h3 className="font-semibold tracking-tight">
            {t("common.allow")}{" "}
            <span className="font-mono text-detail">{interaction.data.tool}</span>?
          </h3>
          <p className="mt-1 text-xs leading-5 text-muted-foreground">
            {interactionLabel(interaction.message) ||
              t("chat.theAgentIsWaitingForYourDecisionBefore")}
          </p>
        </>
      }
      status={
        <span className="text-caption text-muted-foreground">
          {t("chat.thisBlocksTheCurrentTurn")}
        </span>
      }
      actions={
        <>
          <Button
            disabled={busy}
            size="sm"
            type="button"
            variant="outline"
            onClick={() => void decide("reject")}
          >
            {busy ? <Loader2 className="animate-spin" /> : <X />}
            {t("common.reject")}
          </Button>
          <Button
            disabled={busy}
            size="sm"
            type="button"
            variant="secondary"
            onClick={() => void decide("always")}
          >
            <InfinityIcon />
            {t("common.alwaysAllow")}
          </Button>
          <Button disabled={busy} size="sm" type="button" onClick={() => void decide("approve")}>
            {busy ? <Loader2 className="animate-spin" /> : <ShieldCheck />}
            {t("common.approveOnce")}
          </Button>
        </>
      }
    >
      {(interaction.data.agent_id || interaction.data.canvas_node_id) && (
        <dl className="mt-3 grid gap-2 sm:grid-cols-2">
          <Field label={t("common.agent")} value={interaction.data.agent_id ?? ""} />
          <Field label={t("chat.canvasNode")} value={interaction.data.canvas_node_id ?? ""} />
        </dl>
      )}
      {(toolData || !operationData?.reason) && (
        <p className="mt-2 text-xs text-muted-foreground">
          <strong>{t("common.why")}</strong> {toolData?.reason || t("chat.toolReviewReason")}
        </p>
      )}
      {operationData ? (
        <div className="mt-4 space-y-3">
          <dl className="grid gap-3 rounded-xl border border-border/60 bg-background/55 p-3 sm:grid-cols-2">
            <Field label={t("common.action")} value={valueLabel(operationData.action)} />
            <Field label={t("common.scope")} value={valueLabel(operationData.scope)} />
            <Field label={t("common.target")} value={operationData.target} />
            <Field label={t("common.access")} value={valueLabel(operationData.access ?? "")} />
          </dl>
          {operationData.reason && (
            <div className="rounded-lg border border-warning/20 bg-warning/[0.04] px-3 py-2 text-xs leading-5 text-muted-foreground">
              <span className="font-medium text-foreground">{t("common.why")} </span>
              {operationData.reason}
            </div>
          )}
          {operationData.programs && operationData.programs.length > 0 && (
            <div className="flex flex-wrap items-center gap-1.5">
              <span className="text-caption font-medium  text-muted-foreground">
                {t("common.programs")}
              </span>
              {operationData.programs.map((program) => (
                <Badge key={program} variant="outline">
                  <span className="font-mono">{program}</span>
                </Badge>
              ))}
            </div>
          )}
          {operationData.target && (
            <CodeBlock label={t("common.target")} value={operationData.target} />
          )}
        </div>
      ) : (
        argsText &&
        argsText !== "{}" && (
          <div className="mt-4">
            <CodeBlock label={t("common.arguments")} language="json" value={argsText} />
          </div>
        )
      )}

      {error && <Notice className="mt-3">{error}</Notice>}
    </InteractionCard>
  );
}
