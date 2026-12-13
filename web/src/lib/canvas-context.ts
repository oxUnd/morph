import { createContext, useContext } from "react";
import type { ManagedFile } from "./files";

export interface CanvasContextValue {
  sessionId?: string;
  reveal?: (uri: string) => void;
  shared?: boolean;
  visible: boolean;
  open: () => void;
  close: () => void;
  addFile: (file: ManagedFile) => Promise<void>;
}
export const CanvasContext = createContext<CanvasContextValue | null>(null);
export const useCanvas = () => useContext(CanvasContext);
