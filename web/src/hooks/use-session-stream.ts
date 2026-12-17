import { useContext, useEffect, useSyncExternalStore } from "react";
import { SessionStreamContext } from "@/lib/session-stream-context";

export function useSessionStreams() {
  const streams = useContext(SessionStreamContext);
  if (!streams) throw new Error("SessionStreamsProvider is required");
  return streams;
}

export function useSessionActivity() {
  const streams = useSessionStreams();
  return useSyncExternalStore(streams.subscribe, streams.getSnapshot);
}

export function useSessionStream(sessionId: string) {
  const streams = useSessionStreams();
  const stream = streams.get(sessionId);
  const view = useSyncExternalStore(stream.subscribeChat, stream.getSnapshot);
  useEffect(() => stream.retain(), [stream]);
  return {
    ...view,
    sendPrompt: stream.sendPrompt,
    setDraft: stream.setDraft,
    quoteReply: stream.quoteReply,
    removeQuote: stream.removeQuote,
    removeFile: stream.removeFile,
    removeResource: stream.removeResource,
    uploadFiles: stream.upload,
    stop: stream.stop,
    respond: stream.respond,
    clearActionError: stream.clearError,
    actionError: view.error,
  };
}
