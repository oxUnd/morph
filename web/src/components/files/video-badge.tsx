import { Play } from "lucide-react";
import { cn } from "@/lib/utils";

export function VideoBadge({ large = false }: { large?: boolean }) {
  return (
    <span
      aria-hidden="true"
      className="pointer-events-none absolute inset-0 flex items-center justify-center"
    >
      <span
        className={cn(
          "flex items-center justify-center rounded-full border border-white/70 bg-black/55 text-white shadow-sm transition-colors group-hover/poster:bg-black/75 group-focus-visible/poster:bg-black/75",
          large ? "size-11" : "size-6",
        )}
      >
        <Play className={cn("fill-current", large ? "ml-0.5 size-5" : "ml-px size-3")} />
      </span>
    </span>
  );
}
