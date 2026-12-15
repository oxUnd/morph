import { Link, useNavigate, useParams } from "@tanstack/react-router";
import { CanvasWorkspace } from "@/components/canvas/canvas-workspace";
import { Button } from "@/components/ui/button";
import { useMessages } from "@/i18n";

export function SharedCanvasPage() {
  const t = useMessages();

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
          <Link to="/workspace">{t("common.backToWorkspace")}</Link>
        </Button>
      </div>
    </CanvasWorkspace>
  );
}
