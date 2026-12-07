import { Link } from "@tanstack/react-router";
import { ArrowRight } from "lucide-react";
import illustration from "@/assets/homepage-reference.png";
import { BrandLink } from "@/components/brand";
import { Button } from "@/components/ui/button";

export function HomePage() {
  return (
    <div className="min-h-dvh bg-background text-foreground">
      <header className="flex h-[72px] items-center justify-between border-b border-border px-6 sm:px-10">
        <BrandLink />
        <Link
          to="/signin"
          className="rounded-sm text-sm font-medium text-foreground transition-colors hover:text-primary sm:text-base"
        >
          Sign in
        </Link>
      </header>
      <main className="mx-auto max-w-[1360px] px-6 pb-10 pt-16 text-center sm:px-10 sm:pt-24 lg:pt-28">
        <h1 className="mx-auto max-w-[1120px] text-balance text-[clamp(2rem,4.2vw,3.75rem)] font-semibold leading-[1.12] tracking-[-0.035em]">
          An agent for your everyday work.
        </h1>
        <p className="mx-auto mt-6 max-w-[1040px] text-pretty text-lg leading-8 text-muted-foreground sm:text-2xl sm:leading-9">
          Give Morph a task, share your files, and work through it together.
        </p>
        <Button asChild className="mt-8 h-14 rounded-lg px-7 text-lg shadow-none">
          <Link to="/signin">
            Open workspace
            <ArrowRight className="size-5" aria-hidden="true" />
          </Link>
        </Button>
        <div className="home-illustration mx-auto mt-12 max-w-[1216px] sm:mt-16 lg:mt-20">
          <img
            src={illustration}
            width={1536}
            height={1024}
            alt="A pencil-drawn character at a desk, turning a task note into an organized result."
          />
        </div>
      </main>
    </div>
  );
}
