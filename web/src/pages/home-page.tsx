import { Link } from "@tanstack/react-router";
import { ArrowRight } from "lucide-react";
import illustration from "@/assets/homepage-reference.png";
import { BrandLink } from "@/components/brand";
import { Button } from "@/components/ui/button";
import { useMessages } from "@/i18n";

export function HomePage() {
  const t = useMessages();

  return (
    <div className="min-h-dvh bg-background text-foreground">
      <header className="flex h-masthead items-center justify-between border-b border-border px-6 sm:px-10">
        <BrandLink />
        <Link
          to="/signin"
          className="rounded-sm text-sm font-medium text-foreground transition-colors hover:text-primary sm:text-base"
        >
          {t("common.signIn")}
        </Link>
      </header>
      <main className="mx-auto max-w-[1360px] px-6 pb-10 pt-16 text-center sm:px-10 sm:pt-24 lg:pt-28">
        <h1 className="mx-auto max-w-[1120px] text-balance text-display font-semibold leading-[1.12] tracking-[-0.035em]">
          {t("common.anAgentForYourEverydayWork")}
        </h1>
        <p className="mx-auto mt-6 max-w-[1040px] text-pretty text-lg leading-8 text-muted-foreground sm:text-2xl sm:leading-9">
          {t("common.giveMorphATaskShareYourFilesAnd")}
        </p>
        <Button asChild size="hero" className="mt-8 shadow-none">
          <Link to="/signin">
            {t("common.openWorkspace")}
            <ArrowRight className="size-5" aria-hidden="true" />
          </Link>
        </Button>
        <div className="home-illustration mx-auto mt-12 max-w-[1216px] sm:mt-16 lg:mt-20">
          <img
            src={illustration}
            width={1536}
            height={1024}
            alt={t("common.aPencilDrawnCharacterAtADeskTurning")}
          />
        </div>
      </main>
    </div>
  );
}
