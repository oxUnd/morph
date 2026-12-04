import { FileMedia } from "@/components/files/file-link";
import { useFileManager } from "@/lib/file-context";
import type { ArtifactData } from "@/types/api";

export function ArtifactCard({ artifact }: { artifact: ArtifactData }) {
  const manager = useFileManager();
  if (!manager) return null;
  return (
    <FileMedia
      sessionId={manager.sessionId}
      reference={{ path: "", artifact: artifact.id }}
      alt={artifact.filename}
      generated
    />
  );
}
