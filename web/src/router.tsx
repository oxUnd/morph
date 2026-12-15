import {
  createRootRoute,
  createRoute,
  createRouter,
  Navigate,
  Outlet,
  useRouterState,
} from "@tanstack/react-router";
import { AuthGate } from "@/components/auth/auth-gate";
import { AppShell } from "@/components/layout/app-shell";
import { useAuth } from "@/lib/auth";
import { AdminPage } from "@/pages/admin-page";
import { HomePage } from "@/pages/home-page";
import { IndexPage } from "@/pages/index-page";
import { SessionPage } from "@/pages/session-page";
import { SettingsPage } from "@/pages/settings-page";
import { SharePage } from "@/pages/share-page";
import { SharedCanvasPage } from "@/pages/shared-canvas-page";

function RootComponent() {
  const auth = useAuth();
  const pathname = useRouterState({ select: (state) => state.location.pathname });
  if (pathname === "/share" || pathname === "/share/") return <Outlet />;
  if (!auth.token && pathname === "/") return <HomePage />;

  return (
    <AuthGate>
      <AppShell />
    </AuthGate>
  );
}

const rootRoute = createRootRoute({
  component: RootComponent,
});

const indexRoute = createRoute({
  getParentRoute: () => rootRoute,
  path: "/",
  component: IndexPage,
});

const workspaceRoute = createRoute({
  getParentRoute: () => rootRoute,
  path: "/workspace",
  component: () => <IndexPage restoreLatest={false} />,
});

const sessionRoute = createRoute({
  getParentRoute: () => rootRoute,
  path: "/sessions/$sessionId",
  validateSearch: (search: Record<string, unknown>): { agent?: string } => ({
    agent: typeof search.agent === "string" && search.agent ? search.agent : undefined,
  }),
  component: SessionPage,
});

const settingsRoute = createRoute({
  getParentRoute: () => rootRoute,
  path: "/settings",
  component: SettingsPage,
});
const adminRoute = createRoute({
  getParentRoute: () => rootRoute,
  path: "/admin",
  component: AdminPage,
});

const sharedCanvasRoute = createRoute({
  getParentRoute: () => rootRoute,
  path: "/canvases/$sessionId",
  component: SharedCanvasPage,
});

const shareRoute = createRoute({
  getParentRoute: () => rootRoute,
  path: "/share",
  component: SharePage,
});

const signInRoute = createRoute({
  getParentRoute: () => rootRoute,
  path: "/signin",
  component: () => <Navigate to="/" replace />,
});

const routeTree = rootRoute.addChildren([
  indexRoute,
  workspaceRoute,
  sessionRoute,
  sharedCanvasRoute,
  settingsRoute,
  adminRoute,
  signInRoute,
  shareRoute,
]);

export const router = createRouter({
  routeTree,
  defaultPreload: "intent",
  scrollRestoration: true,
});

declare module "@tanstack/react-router" {
  interface Register {
    router: typeof router;
  }
}

declare module "@tanstack/history" {
  interface HistoryState {
    agentReturn?: { sessionId: string; index: number };
  }
}
