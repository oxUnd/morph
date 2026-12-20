import { useParams } from "@tanstack/react-router";
import { CanvasWorkspace } from "@/components/canvas/canvas-workspace";
import { ChatView } from "@/components/chat/chat-view";
import { useSessionList } from "@/hooks/use-session-list";
import { formatSessionTitle } from "@/lib/utils";

export function SessionPage() {
  const { sessionId } = useParams({ from: "/sessions/$sessionId" });
  const sessions = useSessionList();
  const session = sessions.data?.find((item) => item.id === sessionId);

  return (
    <CanvasWorkspace key={sessionId} sessionId={sessionId}>
      <ChatView
        key={sessionId}
        sessionId={sessionId}
        title={formatSessionTitle(session?.name, session?.title)}
      />
    </CanvasWorkspace>
  );
}
