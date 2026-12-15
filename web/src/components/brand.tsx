import { Link } from "@tanstack/react-router";
import { useMessages } from "@/i18n";
import { useAuth } from "@/lib/auth";
import { cn } from "@/lib/utils";
import morphLogo from "../../../misc/morph-logo.png";

export function BrandMark({ className }: { className?: string }) {
  return (
    <img
      src={morphLogo}
      alt=""
      aria-hidden="true"
      width={36}
      height={36}
      className={cn("size-7 shrink-0 rounded-[22.5%] object-contain", className)}
    />
  );
}

export function Brand({ compact = false }: { compact?: boolean }) {
  return compact ? (
    <BrandMark className="size-7" />
  ) : (
    <span className="inline-flex items-center gap-2.5 text-brand font-semibold tracking-[-0.02em]">
      <BrandMark />
      Morph
    </span>
  );
}

export function BrandLink({
  compact = false,
  onNavigate,
}: {
  compact?: boolean;
  onNavigate?: () => void;
}) {
  const t = useMessages();

  const auth = useAuth();
  return (
    <Link
      to={auth.token ? "/workspace" : "/"}
      aria-label={auth.token ? t("common.workspaceHome") : t("common.morphHome")}
      className="inline-flex items-center gap-3 rounded-sm"
      onClick={onNavigate}
    >
      <Brand compact={compact} />
      {compact && <span className="text-sm font-semibold tracking-tight">Morph</span>}
    </Link>
  );
}
