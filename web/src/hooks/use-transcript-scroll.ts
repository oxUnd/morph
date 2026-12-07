import { useCallback, useEffect, useRef, useState } from "react";

export function useTranscriptScroll() {
  const viewportRef = useRef<HTMLDivElement>(null);
  const contentRef = useRef<HTMLDivElement>(null);
  const followingRef = useRef(true);
  const [following, setFollowing] = useState(true);
  const [atLatest, setAtLatest] = useState(true);

  const measure = useCallback(() => {
    const viewport = viewportRef.current;
    if (!viewport) return 0;
    const remaining = viewport.scrollHeight - viewport.scrollTop - viewport.clientHeight;
    setAtLatest(remaining <= 4);
    return remaining;
  }, []);

  const pause = useCallback(() => {
    followingRef.current = false;
    setFollowing(false);
    measure();
  }, [measure]);

  const onScroll = useCallback(() => {
    if (measure() >= 80) pause();
  }, [measure, pause]);

  const jumpToLatest = useCallback(() => {
    followingRef.current = true;
    setFollowing(true);
    const viewport = viewportRef.current;
    if (viewport) viewport.scrollTop = viewport.scrollHeight;
    measure();
  }, [measure]);

  useEffect(() => {
    const viewport = viewportRef.current;
    const content = contentRef.current;
    if (!viewport || !content) return;
    let frame: number | null = null;
    const follow = () => {
      if (frame !== null) return;
      frame = requestAnimationFrame(() => {
        frame = null;
        if (followingRef.current) viewport.scrollTop = viewport.scrollHeight;
        measure();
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
  }, [measure, pause]);

  return {
    viewportRef,
    contentRef,
    following,
    showLatest: !following && !atLatest,
    onScroll,
    pause,
    jumpToLatest,
  };
}
