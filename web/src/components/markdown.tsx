import { Children, isValidElement, memo, type ReactElement } from "react";
import ReactMarkdown, { type Components, defaultUrlTransform } from "react-markdown";
import rehypeSanitize, { defaultSchema } from "rehype-sanitize";
import remarkGfm from "remark-gfm";
import { FileLink, FileMedia } from "@/components/files/file-link";
import { CodeBlock } from "@/components/ui/code-block";
import { useFileBase, useFileManager } from "@/lib/file-context";
import { fileReference } from "@/lib/files";
import { cn } from "@/lib/utils";

const components: Components = {
  pre: ({ children }) => {
    const child = Children.toArray(children)[0];
    if (isValidElement(child)) {
      const code = child as ReactElement<{ children?: string; className?: string }>;
      const label = code.props.className?.replace("language-", "") || "Code";
      return (
        <CodeBlock label={label} value={String(code.props.children ?? "").replace(/\n$/, "")} />
      );
    }
    return <pre>{children}</pre>;
  },
  table: ({ node: _node, ...props }) => (
    <div className="my-3 overflow-x-auto rounded-lg border border-border/70">
      <table {...props} />
    </div>
  ),
  a: function MarkdownLink({ node: _node, href, children, ...props }) {
    const manager = useFileManager();
    const base = useFileBase();
    const reference = manager && href ? fileReference(href, base) : null;
    return reference ? (
      <FileLink reference={reference}>{children}</FileLink>
    ) : (
      <a {...props} href={href} rel="noreferrer" target="_blank">
        {children}
      </a>
    );
  },
  img: function MarkdownImage({ node: _node, src, alt, ...props }) {
    const manager = useFileManager();
    const base = useFileBase();
    const reference = manager && typeof src === "string" ? fileReference(src, base) : null;
    return reference && manager ? (
      <FileMedia sessionId={manager.sessionId} reference={reference} alt={alt ?? ""} />
    ) : (
      <img {...props} src={src} alt={alt ?? ""} />
    );
  },
};

export const Markdown = memo(function Markdown({
  content,
  className,
}: {
  content: string;
  className?: string;
}) {
  const manager = useFileManager();
  const base = useFileBase();
  return (
    <div className={cn("prose-morph min-w-0", className)}>
      <ReactMarkdown
        components={components}
        urlTransform={(url) =>
          manager && fileReference(url, base) ? url : defaultUrlTransform(url)
        }
        rehypePlugins={[
          [
            rehypeSanitize,
            {
              ...defaultSchema,
              protocols: {
                ...defaultSchema.protocols,
                href: [...(defaultSchema.protocols?.href ?? []), "file", "morph-file"],
                src: [...(defaultSchema.protocols?.src ?? []), "file", "morph-file"],
              },
            },
          ],
        ]}
        remarkPlugins={[remarkGfm]}
      >
        {content}
      </ReactMarkdown>
    </div>
  );
});
