import { useMessages } from "@/i18n";
export function WorkingIndicator() {
  const t = useMessages();

  return (
    <span className="inline-flex items-center gap-2">
      <span aria-hidden="true" className="working-dot size-1.5 shrink-0 rounded-full bg-primary" />
      <span className="working-label">{t("common.working")}</span>
    </span>
  );
}
