import { useCallback, useEffect, useRef, useState } from "react";

export function useTranscriptScroll() {
  const viewportRef = useRef<HTMLDivElement>(null);
  const contentRef = useRef<HTMLDivElement>(null);
  const followingRef = useRef(true);
  const [following, setFollowing] = useState(true);

  const pause = useCallback(() => {
    followingRef.current = false;
    setFollowing(false);
  }, []);

  const onScroll = useCallback(() => {
    const viewport = viewportRef.current;
    if (!viewport) return;
    if (viewport.scrollHeight - viewport.scrollTop - viewport.clientHeight >= 80) pause();
  }, [pause]);

  const jumpToLatest = useCallback(() => {
    followingRef.current = true;
    setFollowing(true);
    const viewport = viewportRef.current;
    if (viewport) viewport.scrollTop = viewport.scrollHeight;
  }, []);

  useEffect(() => {
    const viewport = viewportRef.current;
    const content = contentRef.current;
    if (!viewport || !content) return;
    let frame: number | null = null;
    const follow = () => {
      if (!followingRef.current || frame !== null) return;
      frame = requestAnimationFrame(() => {
        frame = null;
        if (followingRef.current) viewport.scrollTop = viewport.scrollHeight;
      });
    };
    // Follow visible layout changes, rather than every incoming token. Hidden
    // reasoning and bounded readers do not change the conversation's height.
    const observer = new ResizeObserver(follow);
    observer.observe(content);
    observer.observe(viewport);
    const onWheel = (event: WheelEvent) => {
      if (event.deltaY < 0) pause();
    };
    const onKeyDown = (event: KeyboardEvent) => {
      if (["ArrowUp", "PageUp", "Home"].includes(event.key)) pause();
    };
    viewport.addEventListener("wheel", onWheel, { passive: true });
    viewport.addEventListener("touchstart", pause, { passive: true });
    viewport.addEventListener("keydown", onKeyDown);
    follow();
    return () => {
      observer.disconnect();
      viewport.removeEventListener("wheel", onWheel);
      viewport.removeEventListener("touchstart", pause);
      viewport.removeEventListener("keydown", onKeyDown);
      if (frame !== null) cancelAnimationFrame(frame);
    };
  }, [pause]);

  return { viewportRef, contentRef, following, onScroll, pause, jumpToLatest };
}
