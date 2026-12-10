import { useQuery } from "@tanstack/react-query";
import { Link, useRouterState } from "@tanstack/react-router";
import { Download, Loader2 } from "lucide-react";
import { useState } from "react";
import { defaultUrlTransform } from "react-markdown";
import { Markdown } from "@/components/markdown";
import { Button } from "@/components/ui/button";
import { api, errorMessage, isApiError } from "@/lib/api";
import { fileKey, fileReference } from "@/lib/files";
import { responseFiles } from "@/lib/response-files";
import {
  downloadSharedFile,
  type SharedResponse,
  sharedFileIndex,
  sharedImageUrl,
  shareIdValid,
} from "@/lib/shares";

export function SharedResponseContent({ response }: { response: SharedResponse }) {
  const [error, setError] = useState("");
  const inline = new Set(
    responseFiles(response.content)
      .filter((file) => file.image)
      .map((file) => fileKey(file.reference)),
  );
  return (
    <>
      <Markdown
        content={response.content}
        document
        urlTransform={(url, key) => {
          const reference = fileReference(url);
          if (reference && sharedFileIndex(response.files, reference) >= 0) return url;
          return key === "href" && /^(https?:|mailto:|#)/i.test(url)
            ? defaultUrlTransform(url)
            : "";
        }}
        components={{
          img: ({ src, alt }) => {
            const reference = typeof src === "string" ? fileReference(src) : null;
            const file = reference
              ? response.files[sharedFileIndex(response.files, reference)]
              : undefined;
            const image = file && sharedImageUrl(file);
            return image ? (
              <img src={image} alt={alt ?? file.name} referrerPolicy="no-referrer" />
            ) : (
              <span>[{alt || "Image unavailable"}]</span>
            );
          },
          a: ({ href, children }) => {
            const reference = href ? fileReference(href) : null;
            const index = reference ? sharedFileIndex(response.files, reference) : -1;
            if (index >= 0 || href?.startsWith("#")) {
              const target = index >= 0 ? `shared-file-${index}` : href?.slice(1);
              return (
                <button
                  type="button"
                  className="text-primary underline underline-offset-4"
                  onClick={() => {
                    if (target) document.getElementById(target)?.scrollIntoView({ block: "start" });
                  }}
                >
                  {children}
                </button>
              );
            }
            return href && /^(https?:|mailto:|#)/i.test(href) ? (
              <a href={href} target="_blank" rel="noreferrer noopener">
                {children}
              </a>
            ) : (
              <span>{children}</span>
            );
          },
        }}
      />
      {response.files.length > 0 && (
        <section aria-label="Shared files" className="mt-8 space-y-6">
          {response.files.map((file, index) => {
            const image = !inline.has(fileKey(file.reference)) && sharedImageUrl(file);
            return (
              <div
                key={fileKey(file.reference)}
                id={`shared-file-${index}`}
                className="scroll-mt-6"
              >
                {image && (
                  <img
                    src={image}
                    alt={file.name}
                    className="mb-2 max-h-[75vh] max-w-full rounded-lg object-contain"
                    referrerPolicy="no-referrer"
                  />
                )}
                <Button
                  variant="outline"
                  className="max-w-full"
                  onClick={() => {
                    try {
                      downloadSharedFile(file);
                      setError("");
                    } catch (failure) {
                      setError(errorMessage(failure));
                    }
                  }}
                >
                  <Download />
                  <span className="truncate">{file.name}</span>
                </Button>
              </div>
            );
          })}
        </section>
      )}
      {error && (
        <p role="alert" className="mt-4 text-sm text-destructive">
          {error}
        </p>
      )}
    </>
  );
}

export function SharePage() {
  const hash = useRouterState({ select: (state) => state.location.hash });
  const id = hash.replace(/^#/, "");
  const valid = shareIdValid(id);
  const snapshot = useQuery({
    queryKey: ["public-share", id],
    queryFn: ({ signal }) => api.publicShare(id, signal),
    enabled: valid,
    retry: false,
    staleTime: 0,
    gcTime: 0,
    refetchOnWindowFocus: "always",
  });
  const unavailable =
    !valid || (snapshot.isError && isApiError(snapshot.error) && snapshot.error.status === 404);
  return (
    <div className="min-h-screen bg-background text-foreground">
      <title>Shared response · Morph</title>
      <meta name="robots" content="noindex,nofollow,noarchive" />
      <meta name="referrer" content="no-referrer" />
      <header className="border-b border-border">
        <div className="mx-auto flex max-w-[880px] items-center justify-between gap-4 px-5 py-5 sm:px-8">
          <Link to="/" className="text-lg font-medium">
            Morph
          </Link>
          <span className="text-xs text-muted-foreground">Shared response · Read only</span>
        </div>
      </header>
      <main className="mx-auto max-w-[880px] px-5 py-8 sm:px-8 sm:py-12">
        {unavailable ? (
          <div className="py-12">
            <h1 className="text-xl font-medium">This sharing link is unavailable</h1>
            <p className="mt-3 text-sm leading-6 text-muted-foreground">
              The link may be incomplete or revoked. Ask the sender for a new link.
            </p>
          </div>
        ) : snapshot.isError ? (
          <div className="py-12">
            <h1 className="text-xl font-medium">Could not load this shared response</h1>
            <p className="mt-3 text-sm leading-6 text-muted-foreground">
              The server may be busy or offline. Please try again.
            </p>
            <Button
              className="mt-4"
              variant="outline"
              disabled={snapshot.isFetching}
              onClick={() => snapshot.refetch()}
            >
              Retry
            </Button>
          </div>
        ) : snapshot.isPending ? (
          <div
            role="status"
            className="flex items-center gap-2 py-12 text-sm text-muted-foreground"
          >
            <Loader2 className="size-4 animate-spin" />
            Loading shared response…
          </div>
        ) : (
          <>
            <h1 className="mb-6 text-sm text-muted-foreground">Shared response</h1>
            <SharedResponseContent response={snapshot.data} />
          </>
        )}
      </main>
    </div>
  );
}
