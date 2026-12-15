import {
  Children,
  createContext,
  isValidElement,
  memo,
  type ReactElement,
  type ReactNode,
  useContext,
} from "react";
import ReactMarkdown, {
  type Components,
  defaultUrlTransform,
  type UrlTransform,
} from "react-markdown";
import rehypeSanitize, { defaultSchema } from "rehype-sanitize";
import remarkGfm from "remark-gfm";
import { FileLink, FileMedia } from "@/components/files/file-link";
import { CodeBlock } from "@/components/ui/code-block";
import { msg, useMessages } from "@/i18n";
import { useFileBase, useFileManager } from "@/lib/file-context";
import { fileReference } from "@/lib/files";
import { cn } from "@/lib/utils";

const MarkdownTableScope = createContext(false);
const MarkdownTableLinkScope = createContext(false);

function MarkdownCode({
  children,
  variant,
}: {
  children?: ReactNode;
  variant: "output" | "document";
}) {
  const t = useMessages();

  const child = Children.toArray(children)[0];
  if (isValidElement(child)) {
    const code = child as ReactElement<{ children?: string; className?: string }>;
    const language = code.props.className?.match(/(?:^|\s)language-([^\s]+)/)?.[1];
    return (
      <CodeBlock
        label={language || t("common.code")}
        language={language}
        value={String(code.props.children ?? "").replace(/\n$/, "")}
        variant={variant}
        className={
          variant === "output"
            ? "[&_pre]:whitespace-pre-wrap [&_pre]:[overflow-wrap:anywhere]"
            : undefined
        }
      />
    );
  }

  return <pre>{children}</pre>;
}

function linkText(children: ReactNode): string {
  return Children.toArray(children)
    .map((child) =>
      typeof child === "string" || typeof child === "number"
        ? String(child)
        : isValidElement<{ children?: ReactNode }>(child)
          ? linkText(child.props.children)
          : "",
    )
    .join("");
}

const components: Components = {
  pre: ({ children }) => <MarkdownCode variant="output">{children}</MarkdownCode>,
  table: ({ node: _node, ...props }) => (
    <MarkdownTableScope value={true}>
      <div className="my-3 overflow-x-auto rounded-lg border border-border/70">
        <table {...props} />
      </div>
    </MarkdownTableScope>
  ),
  a: function MarkdownLink({ node: _node, href, children, ...props }) {
    const manager = useFileManager();
    const base = useFileBase();
    const inTable = useContext(MarkdownTableScope);
    const reference = manager && href ? fileReference(href, base) : null;
    const name = linkText(children);
    if (inTable)
      return (
        <MarkdownTableLinkScope value={true}>
          {reference ? (
            <FileLink reference={reference}>{children}</FileLink>
          ) : (
            <a {...props} href={href} rel="noreferrer" target="_blank">
              {children}
            </a>
          )}
        </MarkdownTableLinkScope>
      );
    if (
      reference &&
      manager &&
      (reference.artifact ||
        /\.(?:png|jpe?g|gif|webp|avif|bmp|heic|heif|mp4|webm|mov|m4v|ogv|mkv|mp3|wav|ogg|m4a|aac|flac|opus|weba|pcm)$/i.test(
          reference.path,
        ))
    )
      return (
        <FileMedia
          sessionId={manager.sessionId}
          reference={reference}
          alt={name}
          generated={!!reference.artifact}
        />
      );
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
    const inTable = useContext(MarkdownTableScope);
    const inLink = useContext(MarkdownTableLinkScope);
    const reference = manager && typeof src === "string" ? fileReference(src, base) : null;
    if (inTable) {
      const label = alt || reference?.path.split("/").pop() || msg("common.image");
      if (inLink) return <span>{label}</span>;
      return reference ? (
        <FileLink reference={reference}>{label}</FileLink>
      ) : src ? (
        <a href={src} rel="noreferrer" target="_blank">
          {label}
        </a>
      ) : (
        <span>{label}</span>
      );
    }
    return reference && manager ? (
      <FileMedia sessionId={manager.sessionId} reference={reference} alt={alt ?? ""} />
    ) : (
      <img {...props} src={src} alt={alt ?? ""} />
    );
  },
};

const documentComponents: Components = {
  ...components,
  pre: ({ children }) => <MarkdownCode variant="document">{children}</MarkdownCode>,
};

const nonInteractiveComponents: Components = {
  a: ({ children, href }) => <span title={href}>{children}</span>,
  pre: ({ children }) => <pre className="overflow-x-auto">{children}</pre>,
  img: ({ alt }) => <span>{alt}</span>,
  input: ({ checked }) => <span aria-hidden="true">{checked ? "☑" : "☐"}</span>,
};

export const Markdown = memo(function Markdown({
  content,
  className,
  document = false,
  interactive = true,
  components: overrides,
  urlTransform,
}: {
  content: string;
  className?: string;
  document?: boolean;
  interactive?: boolean;
  components?: Components;
  urlTransform?: UrlTransform;
}) {
  const manager = useFileManager();
  const base = useFileBase();
  return (
    <div className={cn("prose-morph min-w-0", className)}>
      <ReactMarkdown
        components={{
          ...(document ? documentComponents : components),
          ...(!interactive ? nonInteractiveComponents : {}),
          ...overrides,
        }}
        urlTransform={
          urlTransform ??
          ((url) => (manager && fileReference(url, base) ? url : defaultUrlTransform(url)))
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
