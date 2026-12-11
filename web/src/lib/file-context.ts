import { createContext, useContext } from "react";
import type { CanvasFileSource, FileReference, ManagedFile } from "./files";

export interface FileManagerContext {
  sessionId: string;
  visible: boolean;
  open: (file?: FileReference) => void;
  openCanvas?: (source: CanvasFileSource) => void;
  canvasOnly?: boolean;
  close: () => void;
  attach?: (file: ManagedFile) => void;
  retryGeneration?: (file: ManagedFile) => Promise<void>;
}
export const FileContext = createContext<FileManagerContext | null>(null);
export const FileBaseContext = createContext<FileReference | undefined>(undefined);
export const useFileManager = () => useContext(FileContext);
export const useFileBase = () => useContext(FileBaseContext);
