import { renderToStaticMarkup } from "react-dom/server";
import ReactMarkdown from "react-markdown";
import rehypeSanitize, { defaultSchema } from "rehype-sanitize";
import remarkGfm from "remark-gfm";
import { fileKey, fileReference } from "./files";

const schema = {
  ...defaultSchema,
  protocols: {
    ...defaultSchema.protocols,
    href: [...(defaultSchema.protocols?.href ?? []), "file", "morph-file"],
    src: [...(defaultSchema.protocols?.src ?? []), "file", "morph-file"],
  },
};

export function responseHtml(content: string, images: Map<string, string>): string {
  const body = renderToStaticMarkup(
    <ReactMarkdown
      urlTransform={(url) => url}
      rehypePlugins={[[rehypeSanitize, schema]]}
      remarkPlugins={[remarkGfm]}
      components={{
        img: ({ src, alt }) => {
          const reference = typeof src === "string" ? fileReference(src) : null;
          const data = reference ? images.get(fileKey(reference)) : undefined;
          return data ? <img src={data} alt={alt ?? "Image"} /> : <span>[{alt || "Image"}]</span>;
        },
        a: ({ href, children }) =>
          href && /^(https?:|mailto:)/i.test(href) ? (
            <a href={href} rel="noreferrer noopener">
              {children}
            </a>
          ) : (
            <span>{children}</span>
          ),
      }}
    >
      {content}
    </ReactMarkdown>,
  );
  return `<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1"><meta http-equiv="Content-Security-Policy" content="default-src 'none'; img-src data:; style-src 'unsafe-inline'; base-uri 'none'; form-action 'none'"><title>Morph response</title><style>body{max-width:800px;margin:48px auto;padding:0 24px;font:16px/1.8 system-ui,sans-serif;color:#29333d;overflow-wrap:anywhere}img{max-width:100%;height:auto}pre{overflow:auto;padding:16px;background:#f3f5f7;border-radius:8px}blockquote{border-left:3px solid #ccd5df;padding-left:16px;color:#617080}table{border-collapse:collapse}th,td{border:1px solid #dce1e6;padding:8px}a{color:#416a91}</style></head><body><main>${body}</main></body></html>`;
}
