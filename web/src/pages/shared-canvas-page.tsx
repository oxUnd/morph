import { Link, useNavigate, useParams } from "@tanstack/react-router";
import { CanvasWorkspace } from "@/components/canvas/canvas-workspace";
import { Button } from "@/components/ui/button";

export function SharedCanvasPage() {
  const { sessionId } = useParams({ from: "/canvases/$sessionId" });
  const navigate = useNavigate();
  return (
    <CanvasWorkspace
      key={sessionId}
      sessionId={sessionId}
      shared
      onExit={() => void navigate({ to: "/workspace" })}
    >
      <div className="p-6">
        <Button asChild variant="outline">
          <Link to="/workspace">Back to workspace</Link>
        </Button>
      </div>
    </CanvasWorkspace>
  );
}
