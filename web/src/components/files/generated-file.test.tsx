import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { fireEvent, render, screen } from "@testing-library/react";
import { describe, expect, it, vi } from "vitest";
import { FileContext } from "@/lib/file-context";
import type { ManagedFile } from "@/lib/files";
import { FileMedia } from "./file-link";

const file: ManagedFile = {
  root: "output",
  path: "cat.png",
  name: "cat.png",
  type: "file",
  mime: "image/png",
  size_bytes: 10,
  modified_at: 1,
  generation: { prompt: "A watercolor orange cat beside a red cup", tool: "img_gen" },
};

describe("generated file card", () => {
  it("starts collapsed, exposes the exact prompt and reuses the file without opening it", async () => {
    const client = new QueryClient();
    client.setQueryData(["file", "s", "output:cat.png", "meta"], file);
    const attach = vi.fn();
    render(
      <QueryClientProvider client={client}>
        <FileContext
          value={{ sessionId: "s", visible: false, open: vi.fn(), close: vi.fn(), attach }}
        >
          <FileMedia sessionId="s" reference={file} alt="Generated cat" generated />
        </FileContext>
      </QueryClientProvider>,
    );
    expect(screen.queryByRole("img")).toBeNull();
    expect(
      screen.getByRole("button", { name: /cat.png.*Preview/ }).getAttribute("aria-expanded"),
    ).toBe("false");
    const prompt = screen.getByRole("button", { name: "View generation prompt" });
    expect(
      document.getElementById(prompt.getAttribute("aria-describedby") ?? "")?.textContent,
    ).toContain(file.generation?.prompt);
    fireEvent.click(screen.getByRole("button", { name: "Use cat.png in next message" }));
    expect(attach).toHaveBeenCalledWith(file);
    expect(client.getQueryData(["file", "s", "output:cat.png", "content", 1])).toBeUndefined();
  });
});
