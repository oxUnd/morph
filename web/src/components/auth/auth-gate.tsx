import type { ReactNode } from "react";
import { Button } from "@/components/ui/button";
import { useCurrentUser } from "@/hooks/use-current-user";
import { useMessages } from "@/i18n";
import { isApiError } from "@/lib/api";
import { clearAuth, useAuth } from "@/lib/auth";
import { AuthScreen } from "./auth-screen";

export function AuthGate({ children }: { children: ReactNode }) {
  const t = useMessages();

  const auth = useAuth();
  const user = useCurrentUser();
  if (!auth.token) return <AuthScreen />;
  if (user.isPending)
    return (
      <div
        role="status"
        className="flex min-h-dvh items-center justify-center text-sm text-muted-foreground"
      >
        {t("common.checkingYourAccount")}
      </div>
    );
  const accessRejected =
    isApiError(user.error) &&
    user.error.status >= 400 &&
    user.error.status < 500 &&
    ![408, 429].includes(user.error.status);
  if (user.isError && (!user.data || accessRejected))
    return (
      <div className="flex min-h-dvh flex-col items-center justify-center gap-4 p-6">
        <p role="alert" className="text-sm text-destructive">
          {t("common.couldNotVerifyYourAccount")}
        </p>
        <div className="flex gap-2">
          <Button variant="outline" onClick={() => void user.refetch()}>
            {t("common.retry")}
          </Button>
          <Button variant="ghost" onClick={clearAuth}>
            {t("common.signOut")}
          </Button>
        </div>
      </div>
    );
  return <>{children}</>;
}
