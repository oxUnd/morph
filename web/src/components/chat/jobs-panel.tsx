import {
  Check,
  ChevronDown,
  ChevronLeft,
  Loader2,
  RefreshCw,
  TerminalSquare,
  TriangleAlert,
} from "lucide-react";
import { useEffect, useId, useRef } from "react";
import { Button } from "@/components/ui/button";
import { CloseButton } from "@/components/ui/close-button";
import { CodeBlock } from "@/components/ui/code-block";
import { PanelToggle } from "@/components/ui/panel-toggle";
import type { SessionJobs } from "@/hooks/use-session-jobs";
import { useMessages } from "@/i18n";
import { errorMessage } from "@/lib/api";
import { jobDuration, jobLabel, jobRunning, type ProcessJob } from "@/lib/jobs";
import { cn } from "@/lib/utils";

export function JobsButton({ jobs }: { jobs: SessionJobs }) {
  const t = useMessages();

  return (
    <PanelToggle
      icon={TerminalSquare}
      label={t("common.jobs")}
      open={jobs.open}
      accessibleLabel={t("chat.viewBackgroundJobs")}
      count={jobs.count}
      onClick={() => jobs.setOpen(!jobs.open)}
    />
  );
}

function JobIcon({ job }: { job: ProcessJob }) {
  if (jobRunning(job))
    return (
      <Loader2 className="mt-0.5 size-4 shrink-0 animate-spin text-primary motion-reduce:animate-none" />
    );
  return job.status === "exited" && job.exit_code === 0 ? (
    <Check className="mt-0.5 size-4 shrink-0 text-primary" />
  ) : (
    <TriangleAlert className="mt-0.5 size-4 shrink-0 text-muted-foreground" />
  );
}

export function JobsPanel({ jobs, onInspect }: { jobs: SessionJobs; onInspect: () => void }) {
  const t = useMessages();

  const id = useId();
  const selected = jobs.selected;
  const detail = jobs.detail?.session_id === selected?.session_id ? jobs.detail : undefined;
  const reader = useRef<HTMLElement>(null);
  const selectedId = selected?.session_id;
  useEffect(() => {
    if (!jobs.open || !reader.current) return;
    reader.current.scrollTop = 0;
    if (selectedId) reader.current.focus({ preventScroll: true });
  }, [selectedId, jobs.open]);
  return (
    <aside
      aria-label={t("chat.backgroundJobs")}
      className={cn(
        "pointer-events-auto max-w-sm overflow-hidden rounded-xl bg-card shadow-md",
        jobs.open ? "w-full" : "w-auto",
      )}
    >
      <div className="flex items-center">
        <button
          type="button"
          aria-label={t("chat.backgroundJobsWithValue", {
            0: jobs.count
              ? t("common.runningWithValue", { 0: jobs.count })
              : t("chat.recorded", { 0: jobs.jobs.length }),
          })}
          aria-expanded={jobs.open}
          aria-controls={id}
          className="flex min-w-0 flex-1 items-center gap-2 rounded-xl px-3 py-2.5 text-left text-xs outline-none hover:bg-muted/50 focus-visible:ring-2 focus-visible:ring-inset focus-visible:ring-ring"
          onClick={() => {
            if (!jobs.open) onInspect();
            jobs.setOpen(!jobs.open);
          }}
        >
          <TerminalSquare className="size-4 shrink-0 text-primary" />
          <span className="flex-1 font-medium">{t("common.jobs")}</span>
          <span className="tabular-nums text-muted-foreground">
            {jobs.count ? t("common.runningWithValue", { 0: jobs.count }) : jobs.jobs.length}
          </span>
          <ChevronDown
            className={cn("size-3.5 text-muted-foreground", !jobs.open && "-rotate-90")}
          />
        </button>
        {jobs.open && (
          <CloseButton
            className="mr-1"
            aria-label={t("chat.closeBackgroundJobs")}
            onClick={() => jobs.setOpen(false)}
          />
        )}
      </div>
      {jobs.open && (
        <section
          ref={reader}
          id={id}
          aria-label={t("chat.backgroundJobDetails")}
          // biome-ignore lint/a11y/noNoninteractiveTabindex: the bounded jobs reader needs keyboard scrolling
          tabIndex={0}
          className="max-h-[min(40dvh,24rem)] overflow-auto overscroll-contain px-3 pb-3 outline-none focus-visible:ring-2 focus-visible:ring-inset focus-visible:ring-ring"
        >
          <div className="mb-1 flex items-center justify-between gap-2 text-caption text-muted-foreground">
            <span>{t("chat.currentConversation")}</span>
            <Button
              variant="ghost"
              size="icon-sm"
              aria-label={t("chat.refreshBackgroundJobs")}
              onClick={() => void jobs.refresh()}
            >
              <RefreshCw />
            </Button>
          </div>
          {jobs.loading && (
            <p role="status" className="py-2 text-xs text-muted-foreground">
              {t("common.loadingJobs")}
            </p>
          )}
          {jobs.error && (
            <p role="alert" className="break-words py-2 text-xs text-destructive">
              {t("chat.couldNotLoadJobs")} {errorMessage(jobs.error)}
            </p>
          )}
          {!jobs.loading && !jobs.error && !jobs.jobs.length && (
            <p className="py-2 text-xs text-muted-foreground">
              {t("chat.noBackgroundJobsInThisConversation")}
            </p>
          )}
          {!selected && (
            <ul aria-label={t("chat.backgroundJobList")} className="space-y-1">
              {jobs.jobs.map((job) => (
                <li key={job.session_id}>
                  <button
                    type="button"
                    aria-label={t("common.inspect", { 0: job.description || job.command })}
                    className={cn(
                      "flex w-full items-start gap-2 rounded py-2 text-left text-xs outline-none hover:bg-muted/50 focus-visible:ring-2 focus-visible:ring-inset focus-visible:ring-ring",
                    )}
                    onClick={() => {
                      onInspect();
                      jobs.select(job.session_id);
                    }}
                  >
                    <JobIcon job={job} />
                    <span className="min-w-0 flex-1">
                      <span className="block break-words font-medium [overflow-wrap:anywhere]">
                        {job.description || job.command || job.session_id}
                      </span>
                      <span className="mt-0.5 block text-muted-foreground">
                        {jobLabel(job)} · {jobDuration(job.duration_ms)}
                        {job.monitor ? " · Monitor" : job.service ? " · Service" : ""}
                      </span>
                    </span>
                  </button>
                </li>
              ))}
            </ul>
          )}
          {selected && (
            <section
              aria-label={t("common.selectedJob")}
              className="mt-3 min-w-0 space-y-2 text-xs"
            >
              <Button variant="ghost" size="sm" onClick={() => jobs.select(null)}>
                <ChevronLeft />
                {t("common.backToJobs")}
              </Button>
              <h2 className="break-words font-medium [overflow-wrap:anywhere]">
                {selected.description || selected.command}
              </h2>
              <p className="break-all text-muted-foreground">{selected.session_id}</p>
              <CodeBlock
                label={t("common.command")}
                language="shell"
                value={selected.command}
                variant="document"
              />
              {selected.workdir && (
                <p className="break-words text-muted-foreground">
                  {t("chat.workingDirectory")} {selected.workdir}
                </p>
              )}
              <p>
                {jobLabel(selected)} · {jobDuration(selected.duration_ms)}
                {selected.monitor ? " · Monitor" : selected.service ? " · Service" : ""}
                {selected.exit_code !== undefined ? ` · Exit code ${selected.exit_code}` : ""}
                {selected.signal ? ` · Signal ${selected.signal}` : ""}
              </p>
              {selected.status === "unavailable" && (
                <p className="text-muted-foreground">
                  {t("chat.theOriginalRuntimeIsNoLongerAvailableRetained")}
                </p>
              )}
              {jobs.detailLoading && !detail && (
                <p role="status" className="text-muted-foreground">
                  {t("chat.loadingOutput")}
                </p>
              )}
              {jobs.detailError && (
                <p role="alert" className="break-words text-destructive">
                  {t("chat.couldNotLoadOutput")} {errorMessage(jobs.detailError)}
                </p>
              )}
              {detail && (
                <>
                  {(detail.stdout_truncated ||
                    detail.stderr_truncated ||
                    !!detail.stdout_unrecoverable_bytes ||
                    !!detail.stderr_unrecoverable_bytes) && (
                    <p className="text-muted-foreground">
                      {t("chat.onlyRetainedOutputIsShownSomeOutputWas")}
                    </p>
                  )}
                  {detail.stdout && (
                    <CodeBlock
                      label={t("chat.standardOutput")}
                      value={detail.stdout}
                      variant="document"
                    />
                  )}
                  {detail.stderr && (
                    <CodeBlock
                      label={t("chat.standardError")}
                      value={detail.stderr}
                      variant="document"
                    />
                  )}
                  {!detail.stdout && !detail.stderr && (
                    <p className="text-muted-foreground">{t("chat.noOutputCaptured")}</p>
                  )}
                </>
              )}
            </section>
          )}
        </section>
      )}
    </aside>
  );
}
