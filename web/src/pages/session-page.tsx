import { useQuery } from "@tanstack/react-query";
import { useParams } from "@tanstack/react-router";
import { ChatView } from "@/components/chat/chat-view";
import { FileManagerProvider } from "@/components/files/file-manager-provider";
import { api } from "@/lib/api";
import { queryKeys } from "@/lib/query-keys";
import { formatSessionTitle } from "@/lib/utils";

export function SessionPage() {
  const { sessionId } = useParams({ from: "/sessions/$sessionId" });
  const sessions = useQuery({
    queryKey: queryKeys.sessions,
    queryFn: () => api.listSessions(),
    staleTime: 10_000,
  });
  const session = sessions.data?.items.find((item) => item.id === sessionId);

  return (
    <FileManagerProvider key={sessionId} sessionId={sessionId}>
      <ChatView
        key={sessionId}
        sessionId={sessionId}
        title={formatSessionTitle(session?.name, session?.title)}
      />
    </FileManagerProvider>
  );
}
