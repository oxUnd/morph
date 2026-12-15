import { useQuery } from "@tanstack/react-query";
import { Link } from "@tanstack/react-router";
import { useMessages, valueLabel } from "@/i18n";
import { api } from "@/lib/api";

export function SharedCanvasList() {
  const t = useMessages();

  const query = useQuery({
    queryKey: ["shared-canvases"],
    queryFn: () => api.sharedCanvases(),
    retry: false,
    staleTime: 5000,
  });
  if (!query.data?.items.length) return null;
  return (
    <section
      aria-label={t("canvas.sharedCanvases")}
      className="mt-8 w-full border-t border-border pt-4 text-left"
    >
      <h2 className="mb-3 text-sm font-medium">{t("canvas.sharedWithYou")}</h2>
      <ul className="space-y-2">
        {query.data.items.map((item) => (
          <li key={item.id}>
            <Link
              to="/canvases/$sessionId"
              params={{ sessionId: item.id }}
              className="block rounded border border-border p-3 text-sm text-primary hover:bg-muted"
            >
              {t("canvas.sharedCanvas")} {valueLabel(item.role)}
              <span className="mt-1 block truncate text-xs text-muted-foreground">{item.id}</span>
            </Link>
          </li>
        ))}
      </ul>
    </section>
  );
}
