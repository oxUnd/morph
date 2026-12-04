import { createContext, useContext } from "react";
import type { FileReference, ManagedFile } from "./files";

export interface FileManagerContext {
  sessionId: string;
  visible: boolean;
  open: (file?: FileReference) => void;
  close: () => void;
  attach?: (file: ManagedFile) => void;
}
export const FileContext = createContext<FileManagerContext | null>(null);
export const FileBaseContext = createContext<FileReference | undefined>(undefined);
export const useFileManager = () => useContext(FileContext);
export const useFileBase = () => useContext(FileBaseContext);
