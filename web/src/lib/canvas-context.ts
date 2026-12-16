import { createContext, type RefObject, useContext } from "react";
import type { ManagedFile } from "./files";
import type { ThumbnailCache } from "./thumbnail-cache";

export interface CanvasFileDrop {
  element: HTMLElement;
  drop: (files: ManagedFile[], clientX: number, clientY: number) => void;
}

export interface CanvasContextValue {
  sessionId?: string;
  imageCache?: ThumbnailCache;
  reveal?: (uri: string) => void;
  shared?: boolean;
  visible: boolean;
  fileDrop?: RefObject<CanvasFileDrop | null>;
  open: () => void;
  close: () => void;
  addFile: (file: ManagedFile) => Promise<void>;
}
export const CanvasContext = createContext<CanvasContextValue | null>(null);
export const useCanvas = () => useContext(CanvasContext);
