import { Blob as NodeBlob } from "node:buffer";
import { createHash } from "node:crypto";
import { QueryClient, QueryClientProvider } from "@tanstack/react-query";
import { fireEvent, render, screen, waitFor } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { beforeEach, describe, expect, it, vi } from "vitest";
import { api } from "@/lib/api";
import type { CanvasDocument } from "@/lib/canvas";
import type { CanvasFileItem } from "@/lib/canvas-creative";
import type { CanvasStore } from "@/lib/canvas-store";
import { captureImage } from "@/lib/media-selection";
import { CanvasImageEdit } from "./canvas-image-edit";

const runner = vi.hoisted(() => ({
  state: {
    running: false,
    active: [] as string[],
    steps: [] as { node_id: string }[],
    error: null as string | null,
  },
  getSnapshot: () => runner.state,
  subscribe: () => () => {},
  cancel: vi.fn().mockResolvedValue(undefined),
  run: vi.fn().mockResolvedValue(undefined),
}));
vi.mock("@/hooks/use-session-stream", () => ({
  useSessionStreams: () => ({ get: () => ({ canvasWorkflow: runner }) }),
}));
vi.mock("@/lib/api", () => ({
  api: { canvasModels: vi.fn(), uploadFile: vi.fn(), fileContent: vi.fn() },
  errorMessage: (error: Error) => error.message,
}));
vi.mock("@/lib/media-selection", async () => ({
  ...(await vi.importActual("@/lib/media-selection")),
  captureImage: vi.fn(),
}));

const file = (id: string): CanvasFileItem => ({
  id,
  kind: "file",
  file: {
    root: "output",
    path: `${id}.png`,
    name: `${id}.png`,
    type: "file",
    mime: "image/png",
    size_bytes: 10,
    modified_at: 1,
    artifact: `art_${id}`,
  },
  x: 0,
  y: 0,
  width: 280,
  height: 240,
});
const catalog = {
  model_catalog: {
    image: [
      {
        key: "seedream",
        model: "seedream-model",
        provider: "volcengine",
        adapter: "volcengine-images",
        configured: true,
        controls: { supports_edit: true, supports_mask: false, supports_background: false },
      },
      {
        key: "precise",
        model: "gpt-image-model",
        provider: "openai",
        adapter: "openai-images",
        configured: true,
        controls: { supports_edit: true, supports_mask: true, supports_background: true },
      },
    ],
  },
};

beforeEach(() => {
  vi.stubGlobal("PointerEvent", MouseEvent);
  HTMLElement.prototype.setPointerCapture = vi.fn();
  vi.stubGlobal(
    "ResizeObserver",
    class {
      observe() {}
      disconnect() {}
    },
  );
  runner.state = { running: false, active: [], steps: [], error: null };
  runner.run.mockClear();
  runner.cancel.mockClear();
  vi.mocked(api.fileContent).mockClear();
  vi.mocked(api.uploadFile).mockClear();
  vi.mocked(api.fileContent).mockResolvedValue(
    new NodeBlob(["original image bytes"], { type: "image/png" }) as unknown as Blob,
  );
  vi.spyOn(URL, "createObjectURL").mockReturnValue("blob:frozen-original");
  vi.spyOn(URL, "revokeObjectURL").mockImplementation(() => {});
  vi.spyOn(crypto.subtle, "digest").mockImplementation(async (_algorithm, data) => {
    const bytes = ArrayBuffer.isView(data)
      ? new Uint8Array(data.buffer, data.byteOffset, data.byteLength)
      : new Uint8Array(data);
    return new Uint8Array(createHash("sha256").update(bytes).digest()).buffer;
  });
  HTMLDialogElement.prototype.showModal = function () {
    this.open = true;
  };
  vi.mocked(api.canvasModels).mockResolvedValue(
    catalog as unknown as Awaited<ReturnType<typeof api.canvasModels>>,
  );
});

function setup() {
  let document: CanvasDocument = {
    format: "morph.canvas",
    version: 1,
    items: [
      file("first"),
      file("second"),
      {
        id: "generation",
        kind: "generation",
        modality: "image",
        prompt: "Source",
        x: 0,
        y: 0,
        width: 360,
        height: 440,
        settings: { model_key: "precise" },
        active_version: "v1",
        versions: [
          {
            id: "v1",
            file_id: "first",
            created_at: 1,
            prompt: "Source",
            settings: { model_key: "seedream" },
          },
          { id: "v2", file_id: "second", created_at: 2, prompt: "Changed" },
        ],
      },
    ],
  };
  const change = vi.fn((next: CanvasDocument) => {
    document = next;
  });
  const store = {
    sessionId: "session",
    getSnapshot: () => ({ document, role: "owner", serverRuns: true, error: null }),
    change,
  } as unknown as CanvasStore;
  const onCreated = vi.fn();
  const onContinue = vi.fn();
  const client = new QueryClient({ defaultOptions: { queries: { retry: false } } });
  const element = (source: CanvasFileItem) => (
    <QueryClientProvider client={client}>
      <CanvasImageEdit
        store={store}
        source={source}
        referenceId="generation"
        onCreated={onCreated}
        onContinue={onContinue}
        onClose={vi.fn()}
      />
    </QueryClientProvider>
  );
  const view = render(element(file("first")));
  const image = screen.getByRole("img") as HTMLImageElement;
  Object.defineProperties(image, { naturalWidth: { value: 120 }, naturalHeight: { value: 80 } });
  fireEvent.load(image);
  return {
    ...view,
    client,
    store,
    change,
    onCreated,
    onContinue,
    get: () => document,
    replace: (next: CanvasDocument) => {
      document = next;
    },
    updateSource: () => view.rerender(element(file("second"))),
  };
}

function chooseArea() {
  fireEvent.click(screen.getByText("Precise selection"));
  fireEvent.change(screen.getByLabelText("Image region width"), { target: { value: "50" } });
  fireEvent.change(screen.getByLabelText("Image region height"), { target: { value: "50" } });
}

describe("exact Canvas image editing", () => {
  it("keeps configured model choices inside the nonmodal image editor", async () => {
    const view = setup();
    await screen.findByText("seedream-model · volcengine");
    fireEvent.click(screen.getByRole("button", { name: "Brush selection" }));
    const settings = screen.getByText("Model settings").closest("details");
    if (!settings?.open) fireEvent.click(screen.getByText("Model settings"));
    const trigger = screen.getByRole("combobox", { name: "Image edit model" });
    await userEvent.click(trigger);
    expect(screen.getByRole("listbox").closest('[role="dialog"]')).toBe(screen.getByRole("dialog"));
    await userEvent.click(screen.getByRole("option", { name: "precise" }));
    expect(trigger.textContent).toContain("precise");
    expect(screen.queryByRole("listbox")).toBeNull();
    expect(screen.queryByText(/Choose a configured model/)).toBeNull();
    expect(document.activeElement).toBe(trigger);
    expect(view.change).not.toHaveBeenCalled();
    expect(runner.run).not.toHaveBeenCalled();
  });

  it("pins the displayed file and its version model when the current version changes", async () => {
    const view = setup();
    await screen.findByText("seedream-model · volcengine");
    view.replace({
      ...view.get(),
      items: view
        .get()
        .items.map((item) =>
          item.kind === "generation" ? { ...item, active_version: "v2" } : item,
        ),
    });
    view.updateSource();
    expect(screen.getByRole("img").getAttribute("alt")).toBe("first.png");
    await waitFor(() =>
      expect(screen.getByRole("img").getAttribute("src")).toBe("blob:frozen-original"),
    );
    expect(api.fileContent).toHaveBeenCalledOnce();
    expect(api.fileContent).toHaveBeenCalledWith("session", file("first").file);
    expect(URL.createObjectURL).toHaveBeenCalledWith(
      await vi.mocked(api.fileContent).mock.results[0].value,
    );
    vi.mocked(api.fileContent).mockResolvedValue(
      new NodeBlob(["overwritten later bytes"], { type: "image/png" }) as unknown as Blob,
    );
    await view.client.invalidateQueries({ queryKey: ["canvas-edit-original"] });
    expect(api.fileContent).toHaveBeenCalledOnce();
    expect(screen.getByRole("img").getAttribute("src")).toBe("blob:frozen-original");
    chooseArea();
    fireEvent.change(screen.getByLabelText("Image edit direction"), {
      target: { value: "Change only the scarf" },
    });
    fireEvent.click(screen.getByRole("button", { name: "Generate edit" }));
    await waitFor(() => expect(runner.run).toHaveBeenCalledOnce());
    const created = view
      .get()
      .items.find((item) => item.kind === "generation" && item.id !== "generation");
    expect(created).toMatchObject({
      settings: {
        model_key: "seedream",
        operation: "inpaint",
        source_width: 120,
        source_height: 80,
        source_sha256: createHash("sha256").update("original image bytes").digest("hex"),
      },
    });
    expect(view.get().edges).toContainEqual(
      expect.objectContaining({ source: "first", target: created?.id }),
    );
    expect(view.get().edges?.some((edge) => edge.source === "generation")).toBe(false);
    expect(api.uploadFile).not.toHaveBeenCalled();
  });

  it("refuses a removed source before modifying the board or starting Chat", async () => {
    const view = setup();
    await screen.findByText("seedream-model · volcengine");
    view.replace({ ...view.get(), items: view.get().items.filter((item) => item.id !== "first") });
    chooseArea();
    fireEvent.change(screen.getByLabelText("Image edit direction"), {
      target: { value: "Change scarf" },
    });
    fireEvent.click(screen.getByRole("button", { name: "Generate edit" }));
    expect(await screen.findByRole("alert")).toHaveProperty(
      "textContent",
      "The selected source file changed or was removed. Reopen the editor.",
    );
    expect(view.change).not.toHaveBeenCalled();
    expect(runner.run).not.toHaveBeenCalled();
  });

  it("does not silently replace an unsupported selected model for transparency", async () => {
    setup();
    await screen.findByText("seedream-model · volcengine");
    fireEvent.click(screen.getByRole("button", { name: "Background" }));
    expect(screen.getByRole("button", { name: "Generate edit" })).toHaveProperty("disabled", true);
    expect(screen.getByLabelText("Image edit model").textContent).toContain("seedream");
    expect(screen.getByRole("status").textContent).toContain("Choose a configured model");
    expect(runner.run).not.toHaveBeenCalled();
  });

  it("checks the captured source again after asynchronous edit preparation", async () => {
    const view = setup();
    await screen.findByText("seedream-model · volcengine");
    vi.mocked(captureImage).mockResolvedValue(
      new File(["crop"], "crop.png", { type: "image/png" }),
    );
    let accept: (file: CanvasFileItem["file"]) => void = () => {};
    vi.mocked(api.uploadFile).mockImplementation(
      () =>
        new Promise((done) => {
          accept = done;
        }),
    );
    fireEvent.click(screen.getByRole("button", { name: /^Crop$/ }));
    fireEvent.click(screen.getByRole("button", { name: "Save cropped version" }));
    await waitFor(() => expect(api.uploadFile).toHaveBeenCalledOnce());
    view.replace({
      ...view.get(),
      items: view
        .get()
        .items.map((item) =>
          item.id === "first" && item.kind === "file"
            ? { ...item, file: { ...item.file, path: "replacement.png" } }
            : item,
        ),
    });
    accept(file("cropped").file);
    expect((await screen.findByRole("alert")).textContent).toContain(
      "source file changed while preparing the edit",
    );
    expect(view.change).not.toHaveBeenCalled();
    expect(runner.run).not.toHaveBeenCalled();
  });
  it("requires an explicit region and supports undo and redo without changing the board", async () => {
    const view = setup();
    await screen.findByText("seedream-model · volcengine");
    expect(screen.getByRole("dialog").getAttribute("aria-modal")).toBe("false");
    fireEvent.change(screen.getByLabelText("Image edit direction"), {
      target: { value: "Change scarf" },
    });
    expect(screen.getByRole("button", { name: "Generate edit" })).toHaveProperty("disabled", true);
    chooseArea();
    expect(screen.getByRole("button", { name: "Generate edit" })).toHaveProperty("disabled", false);
    fireEvent.click(screen.getByRole("button", { name: "Undo image selection" }));
    expect(screen.getByRole("button", { name: "Generate edit" })).toHaveProperty("disabled", true);
    fireEvent.click(screen.getByRole("button", { name: "Redo image selection" }));
    expect(screen.getByRole("button", { name: "Generate edit" })).toHaveProperty("disabled", false);
    expect(view.change).not.toHaveBeenCalled();
    expect(runner.run).not.toHaveBeenCalled();
  });

  it("lets keyboard users resize a retained selection without redrawing it", async () => {
    setup();
    await screen.findByText("seedream-model · volcengine");
    chooseArea();
    fireEvent.keyDown(screen.getByRole("button", { name: "Resize selection se" }), {
      key: "ArrowRight",
    });
    expect(screen.getByLabelText("Image region width")).toHaveProperty("value", "50.25");
    fireEvent.keyDown(screen.getByRole("application", { name: "Image editing canvas" }), {
      key: "ArrowRight",
      shiftKey: true,
    });
    expect(screen.getByLabelText("Image region x")).toHaveProperty("value", "2");
    expect(runner.run).not.toHaveBeenCalled();
  });

  it("shows crop output dimensions and retains the result in the editor", async () => {
    const view = setup();
    await screen.findByText("seedream-model · volcengine");
    vi.mocked(captureImage).mockResolvedValue(
      new File(["crop"], "crop.png", { type: "image/png" }),
    );
    vi.mocked(api.uploadFile).mockResolvedValue(file("cropped").file);
    fireEvent.click(screen.getByRole("button", { name: /^Crop$/ }));
    await userEvent.click(screen.getByRole("combobox", { name: "Crop aspect ratio" }));
    await userEvent.click(screen.getByRole("option", { name: "Square · 1:1" }));
    expect(screen.getByText(/Output 80 × 80 px/)).toBeTruthy();
    fireEvent.click(screen.getByRole("button", { name: "Save cropped version" }));
    expect(await screen.findByRole("button", { name: "Compare original" })).toBeTruthy();
    expect(screen.getByRole("dialog")).toBeTruthy();
    const resultImage = await screen.findByRole("img", { name: "Edited result" });
    Object.defineProperties(resultImage, {
      naturalWidth: { value: 80 },
      naturalHeight: { value: 80 },
    });
    fireEvent.load(resultImage);
    expect(screen.getByText("Edited result · 80 × 80")).toBeTruthy();
    fireEvent.click(screen.getByRole("button", { name: "Pan image" }));
    const canvas = screen.getByRole("application", { name: "Image editing canvas" });
    fireEvent.pointerDown(canvas, { button: 0, clientX: 100, clientY: 100 });
    fireEvent.pointerMove(canvas, { clientX: 140, clientY: 120 });
    fireEvent.pointerUp(canvas);
    expect(
      screen.getByRole("img", { name: "first.png" }).parentElement?.parentElement?.style.transform,
    ).toContain("40px");
    expect(view.onCreated).toHaveBeenCalledOnce();
    expect(runner.run).not.toHaveBeenCalled();
    expect(captureImage).toHaveBeenCalledWith(
      expect.any(HTMLImageElement),
      expect.objectContaining({ height: 100 }),
      expect.any(String),
    );
  });

  it("allows single-sided expansion and reports its exact output dimensions", async () => {
    const view = setup();
    await screen.findByText("seedream-model · volcengine");
    fireEvent.click(screen.getByRole("button", { name: /^Crop$/ }));
    await userEvent.click(screen.getByRole("combobox", { name: "Crop aspect ratio" }));
    await userEvent.click(screen.getByRole("option", { name: "Square · 1:1" }));
    fireEvent.click(screen.getByRole("button", { name: /^Expand$/ }));
    expect(screen.getByRole("combobox", { name: "Expansion aspect ratio" }).textContent).toContain(
      "Free",
    );
    for (const side of ["left", "top", "bottom"])
      fireEvent.change(screen.getByLabelText(`Expansion ${side}`), { target: { value: "0" } });
    fireEvent.change(screen.getByLabelText("Expansion right"), { target: { value: "50" } });
    expect(screen.getByText("Output 180 × 80 px")).toBeTruthy();
    expect(screen.getByRole("button", { name: "Drag expansion right edge" })).toBeTruthy();
    expect(view.change).not.toHaveBeenCalled();
    expect(runner.run).not.toHaveBeenCalled();
  });
  it("projects the owning Chat branch and continues from its retained result", async () => {
    const view = setup();
    await screen.findByText("seedream-model · volcengine");
    chooseArea();
    fireEvent.change(screen.getByLabelText("Image edit direction"), {
      target: { value: "Change scarf" },
    });
    fireEvent.click(screen.getByRole("button", { name: "Generate edit" }));
    await waitFor(() => expect(runner.run).toHaveBeenCalledOnce());
    const id = runner.run.mock.calls[0][0][0] as string;
    runner.state = { running: true, active: [id], steps: [{ node_id: id }], error: null };
    view.updateSource();
    fireEvent.click(await screen.findByRole("button", { name: "Stop this edit" }));
    expect(runner.cancel).toHaveBeenCalledWith(id);
    const output = file("retained-output");
    const completedDocument = view.get();
    const completedItems = completedDocument.items.map((item) =>
      item.id === id && item.kind === "generation"
        ? {
            ...item,
            status: "completed" as const,
            active_version: "edited-v1",
            versions: [
              { id: "edited-v1", file_id: output.id, created_at: 3, prompt: "Change scarf" },
            ],
          }
        : item,
    );
    view.replace({ ...completedDocument, items: [...completedItems, output] });
    runner.state = { running: false, active: [], steps: [], error: null };
    view.updateSource();
    fireEvent.click(await screen.findByRole("button", { name: "Continue editing" }));
    expect(view.onContinue).toHaveBeenCalledWith(output, id);
    expect(screen.getByRole("img", { name: "first.png" })).toBeTruthy();
  });
  it("submits numbered annotations as one pinned Chat step with no mask or competing region", async () => {
    const view = setup();
    await screen.findByText("seedream-model · volcengine");
    fireEvent.change(screen.getByLabelText("Image edit direction"), {
      target: { value: "An unrelated single-area instruction" },
    });
    fireEvent.click(screen.getByRole("button", { name: /^Annotations$/ }));
    expect(screen.getByLabelText("Image edit direction")).toHaveProperty("value", "");
    fireEvent.click(screen.getByRole("button", { name: /Add annotation/ }));
    fireEvent.click(screen.getByRole("button", { name: /Add annotation/ }));
    await userEvent.type(
      screen.getByLabelText("Instruction for annotation 1"),
      "Make the scarf blue",
    );
    await userEvent.type(screen.getByLabelText("Instruction for annotation 2"), "Add a small star");
    expect(screen.getByText(/instructions will be interpreted together/)).toBeTruthy();
    fireEvent.click(screen.getByText(/Reference images ·/));
    fireEvent.click(screen.getByLabelText("second.png"));
    expect(screen.getByText("image#2")).toBeTruthy();
    expect(screen.getByRole("button", { name: "Generate edit" })).toHaveProperty("disabled", false);
    fireEvent.click(screen.getByRole("button", { name: "Generate edit" }));
    await waitFor(() => expect(runner.run).toHaveBeenCalledOnce());
    const generated = view
      .get()
      .items.find((item) => item.kind === "generation" && item.id !== "generation");
    expect(generated).toMatchObject({
      settings: {
        operation: "inpaint",
        edits: [
          {
            id: "1",
            region: { x: 45, y: 45, width: 10, height: 10 },
            label: "Make the scarf blue",
          },
          { id: "2", label: "Add a small star" },
        ],
        source_sha256: createHash("sha256").update("original image bytes").digest("hex"),
      },
    });
    if (generated?.kind !== "generation") throw new Error("Missing generated step");
    expect(generated.settings).not.toHaveProperty("region");
    expect(view.get().edges?.filter((edge) => edge.target === generated.id)).toEqual([
      expect.objectContaining({ source: "first", role: "subject" }),
      expect.objectContaining({ source: "second", role: "reference" }),
    ]);
    expect(api.uploadFile).not.toHaveBeenCalled();
  });

  it("renumbers after deletion and restores annotations and instructions with undo", async () => {
    setup();
    await screen.findByText("seedream-model · volcengine");
    fireEvent.click(screen.getByRole("button", { name: /^Annotations$/ }));
    fireEvent.click(screen.getByRole("button", { name: /Add annotation/ }));
    await userEvent.type(screen.getByLabelText("Instruction for annotation 1"), "First change");
    fireEvent.click(screen.getByRole("button", { name: /Add annotation/ }));
    await userEvent.type(screen.getByLabelText("Instruction for annotation 2"), "Second change");
    fireEvent.click(screen.getByRole("button", { name: "Remove annotation 1" }));
    expect(screen.getByLabelText("Instruction for annotation 1")).toHaveProperty(
      "value",
      "Second change",
    );
    expect(screen.queryByLabelText("Instruction for annotation 2")).toBeNull();
    fireEvent.click(screen.getByRole("button", { name: "Undo image selection" }));
    expect(screen.getByLabelText("Instruction for annotation 1")).toHaveProperty(
      "value",
      "First change",
    );
    expect(screen.getByLabelText("Instruction for annotation 2")).toHaveProperty(
      "value",
      "Second change",
    );
    fireEvent.click(screen.getByRole("button", { name: "Redo image selection" }));
    expect(screen.getByLabelText("Instruction for annotation 1")).toHaveProperty(
      "value",
      "Second change",
    );
    expect(runner.run).not.toHaveBeenCalled();
  });

  it("turns a single click into an adjustable numbered area and keeps input optional only for common guidance", async () => {
    setup();
    await screen.findByText("seedream-model · volcengine");
    fireEvent.click(screen.getByRole("button", { name: /^Annotations$/ }));
    const original = screen.getByRole("img", { name: "first.png" });
    vi.spyOn(original, "getBoundingClientRect").mockReturnValue(new DOMRect(0, 0, 120, 80));
    fireEvent.pointerDown(original, { button: 0, clientX: 60, clientY: 40 });
    fireEvent.pointerUp(screen.getByRole("application", { name: "Image editing canvas" }));
    expect(screen.getByRole("group", { name: "Annotation 1 region" }).style.width).toBe("10%");
    expect(screen.getByRole("button", { name: "Generate edit" })).toHaveProperty("disabled", true);
    fireEvent.click(screen.getByText("Precise selection"));
    expect(screen.getByLabelText("Image region x")).toHaveProperty("value", "45");
    fireEvent.change(screen.getByLabelText("Image region width"), { target: { value: "20" } });
    expect(screen.getByRole("group", { name: "Annotation 1 region" }).style.width).toBe("20%");
    await userEvent.type(screen.getByLabelText("Instruction for annotation 1"), "Change this area");
    expect(screen.getByLabelText("Image edit direction")).toHaveProperty("value", "");
    expect(screen.getByRole("button", { name: "Generate edit" })).toHaveProperty("disabled", false);
    for (let count = 1; count < 8; count++)
      fireEvent.click(screen.getByRole("button", { name: /Add annotation/ }));
    expect(screen.getByRole("button", { name: /Add annotation/ })).toHaveProperty("disabled", true);
    expect(screen.getAllByRole("textbox", { name: /Instruction for annotation/ })).toHaveLength(8);
  });
});
