import { useQuery } from "@tanstack/react-query";
import { useParams } from "@tanstack/react-router";
import { CanvasWorkspace } from "@/components/canvas/canvas-workspace";
import { ChatView } from "@/components/chat/chat-view";
import { useSessionList } from "@/hooks/use-session-list";
import { api } from "@/lib/api";
import { queryKeys } from "@/lib/query-keys";
import { formatSessionTitle } from "@/lib/utils";

export function SessionPage() {
  const { sessionId } = useParams({ from: "/sessions/$sessionId" });
  const sessions = useSessionList();
  const listed = sessions.data?.find((item) => item.id === sessionId);
  // Search and direct links can open a conversation outside the loaded pages.
  const detail = useQuery({
    queryKey: [...queryKeys.sessions, "detail", sessionId],
    queryFn: ({ signal }) => api.getSession(sessionId, signal),
    enabled: !sessions.isPending && !listed,
  });
  const session = listed ?? detail.data;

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
