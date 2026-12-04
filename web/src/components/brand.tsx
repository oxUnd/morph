import { cn } from "@/lib/utils";
export function BrandMark({ className }: { className?: string }) {
  return (
    <span
      className={cn("inline-flex items-center justify-center text-primary", className)}
      aria-hidden="true"
    >
      <svg viewBox="0 0 32 32" className="size-5" fill="none">
        <title>Morph</title>
        <path
          d="M7 23V10l9 8 9-8v13"
          stroke="currentColor"
          strokeWidth="2"
          strokeLinecap="round"
          strokeLinejoin="round"
        />
      </svg>
    </span>
  );
}
export function Brand({ compact = false }: { compact?: boolean }) {
  return compact ? (
    <BrandMark className="size-7" />
  ) : (
    <span className="text-[19px] font-semibold tracking-[-0.02em]">Morph</span>
  );
}
