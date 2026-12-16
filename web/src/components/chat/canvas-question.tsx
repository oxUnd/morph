import { LocateFixed } from "lucide-react";
import { useState } from "react";
import { useMessages, valueLabel } from "@/i18n";
import { useCanvas } from "@/lib/canvas-context";
import type { CanvasQuestion } from "@/lib/canvas-question";
import { canvasUri } from "@/lib/input-resources";
import { ComposerAttachments } from "./composer-attachments";

function Prompt({ question: q, sessionId }: { question: CanvasQuestion; sessionId?: string }) {
  const t = useMessages();
  const canvas = useCanvas();
  const session = sessionId ?? canvas?.sessionId;
  const [expanded, setExpanded] = useState(false);
  const settings = q.settings;
  const operation = settings.operation;
  const kind =
    operation === "inpaint"
      ? t("chat.canvasEdit")
      : operation === "expand"
        ? t("chat.canvasExpand")
        : operation === "remove_background"
          ? t("chat.canvasCutout")
          : operation === "depth"
            ? t("canvas.extractVideoDepth")
            : q.modality
              ? t("canvas.generation", { 0: valueLabel(q.modality) })
              : undefined;
  const metadata = [
    kind,
    q.again && t("canvas.generateAgain"),
    !settings.ratio_source && settings.ratio,
    settings.size !== settings.ratio && settings.size,
    !settings.duration_source &&
      settings.duration &&
      t("chat.canvasSeconds", { 0: settings.duration }),
    settings.count &&
      settings.count > 1 &&
      t(q.modality === "image" ? "chat.canvasImages" : "chat.canvasOutputs", { 0: settings.count }),
  ].filter(Boolean);
  const locate = session && q.node_id && canvas?.reveal;
  const long = q.prompt.length > 240 || q.prompt.split("\n").length > 5;
  return (
    <div className="min-w-0">
      {session && q.references.length > 0 && (
        <ComposerAttachments
          sessionId={session}
          files={q.references.map((file, index) => ({ id: String(index), file }))}
        />
      )}
      {q.prompt && (
        <p className="whitespace-pre-wrap text-base leading-7 [overflow-wrap:anywhere]">
          {long && !expanded
            ? `${q.prompt.split("\n").slice(0, 5).join("\n").slice(0, 240).trimEnd()}…`
            : q.prompt}
        </p>
      )}
      {long && (
        <button
          type="button"
          aria-expanded={expanded}
          onClick={() => setExpanded(!expanded)}
          className="mt-1 text-xs text-muted-foreground hover:text-foreground"
        >
          {expanded ? t("chat.canvasLess") : t("chat.canvasMore")}
        </button>
      )}
      {settings.edits?.map((edit) => (
        <p key={edit.id} className="mt-1 whitespace-pre-wrap leading-6 [overflow-wrap:anywhere]">
          <span className="mr-2 text-xs text-muted-foreground">{edit.id}</span>
          {edit.label}
        </p>
      ))}
      {(metadata.length > 0 || locate) && (
        <div className="mt-2 flex flex-wrap items-center gap-x-3 gap-y-1 text-xs text-muted-foreground">
          {metadata.length > 0 && <span>{metadata.join(" · ")}</span>}
          {session && locate && (
            <button
              type="button"
              className="inline-flex items-center gap-1 py-1 hover:text-primary"
              onClick={() => locate(canvasUri({ session, item: q.node_id }))}
            >
              <LocateFixed size={13} />
              {t("chat.canvasLocate")}
            </button>
          )}
        </div>
      )}
    </div>
  );
}

export function CanvasQuestionBody({
  questions,
  sessionId,
}: {
  questions: CanvasQuestion[];
  sessionId?: string;
}) {
  const t = useMessages();
  const primary = questions.find((q) => q.target) ?? questions[0];
  const rest = questions.filter((q) => q !== primary);
  return (
    <>
      <Prompt question={primary} sessionId={sessionId} />
      {rest.length > 0 && (
        <details className="mt-2 border-t border-border/60 pt-2">
          <summary className="cursor-pointer text-xs text-muted-foreground hover:text-foreground">
            {t(rest.every((q) => !q.target) ? "chat.canvasUpstream" : "chat.canvasOther", {
              0: rest.length,
            })}
          </summary>
          <div className="mt-3 space-y-3">
            {rest.map((q) => (
              <Prompt key={q.node_id} question={q} sessionId={sessionId} />
            ))}
          </div>
        </details>
      )}
    </>
  );
}
