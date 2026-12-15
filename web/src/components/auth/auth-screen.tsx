import { useQuery, useQueryClient } from "@tanstack/react-query";
import { Info, Loader2 } from "lucide-react";
import { type FormEvent, useState } from "react";
import { BrandLink } from "@/components/brand";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { msg, useMessages } from "@/i18n";
import { api, errorMessage } from "@/lib/api";
import { setAuth } from "@/lib/auth";

type Mode = "login" | "signup" | "install";

function errorText(error: unknown): string {
  return error instanceof Error ? errorMessage(error) : msg("common.somethingWentWrong");
}

export function AuthScreen() {
  const t = useMessages();

  const queryClient = useQueryClient();
  const health = useQuery({
    queryKey: ["health"],
    queryFn: () => api.health(),
    retry: false,
    staleTime: 15_000,
  });
  const setupRequired = health.data?.setup_required === true;
  const [mode, setMode] = useState<Mode | null>(null);
  const activeMode: Mode = mode ?? (setupRequired ? "install" : "login");
  const [username, setUsername] = useState("");
  const [password, setPassword] = useState("");
  const [confirm, setConfirm] = useState("");
  const [signupCode, setSignupCode] = useState("");
  const [error, setError] = useState<string | null>(null);
  const [submitting, setSubmitting] = useState(false);

  async function handleSubmit(event: FormEvent) {
    event.preventDefault();
    setError(null);
    if (!username.trim() || !password) {
      setError(t("common.usernameAndPasswordAreRequired"));
      return;
    }
    if (activeMode !== "login" && !/^[A-Za-z0-9_.-]{3,63}$/.test(username.trim())) {
      setError(t("common.usernameMustBe363LettersNumbersUnderscores"));
      return;
    }
    if (activeMode !== "login" && new TextEncoder().encode(password).length < 8) {
      setError(t("common.passwordIsTooShortUse8OrMore"));
      return;
    }
    if ((activeMode === "install" || activeMode === "signup") && password !== confirm) {
      setError(t("common.passwordsDoNotMatch"));
      return;
    }
    if (activeMode !== "login" && new TextEncoder().encode(password).length > 255) {
      setError(t("common.passwordMustBeAtMost255UTF8"));
      return;
    }
    if (activeMode === "signup" && !signupCode.trim()) {
      setError(t("common.anInvitationCodeIsRequiredToCreateAn"));
      return;
    }
    setSubmitting(true);
    try {
      if (activeMode === "install") {
        await api.install(username.trim(), password);
      } else if (activeMode === "signup") {
        await api.signup(username.trim(), password, signupCode.trim());
      }
      const session = await api.login(username.trim(), password);
      queryClient.clear();
      setAuth(session.token, session.username);
    } catch (submitError) {
      setError(errorText(submitError));
    } finally {
      setSubmitting(false);
    }
  }

  const switchMode = (next: Mode) => {
    setMode(next);
    setError(null);
    setConfirm("");
  };

  return (
    <div className="flex min-h-dvh flex-col bg-background text-foreground">
      <header className="flex h-masthead shrink-0 items-center px-6 sm:px-10">
        <BrandLink />
      </header>
      <main className="flex flex-1 items-center justify-center px-6 pb-16 pt-8 sm:pb-24">
        <section className="w-full max-w-[360px]" aria-labelledby="auth-title">
          <header className="mb-8">
            <h1 id="auth-title" className="text-page font-medium leading-9 tracking-[-0.025em]">
              {activeMode === "install"
                ? t("common.setUpMorph")
                : activeMode === "signup"
                  ? t("common.createYourAccount")
                  : t("common.signIn")}
            </h1>
            <p className="mt-2 text-sm leading-6 text-muted-foreground">
              {activeMode === "install"
                ? t("common.createTheFirstAdministratorAccountToGetStarted")
                : activeMode === "signup"
                  ? t("common.useYourInvitationToJoinThisWorkspace")
                  : t("common.continueToYourWorkspace")}
            </p>
          </header>

          {health.isPending ? (
            <div
              role="status"
              className="flex items-center gap-2 py-6 text-sm text-muted-foreground"
            >
              <Loader2 className="size-4 animate-spin" aria-hidden="true" />
              {t("common.connectingToMorph")}
            </div>
          ) : health.isError ? (
            <div role="alert" className="space-y-3 text-sm leading-6">
              <p className="font-medium text-destructive">{t("common.couldNotConnectToMorph")}</p>
              <p className="break-words text-muted-foreground">{errorText(health.error)}</p>
              <Button variant="outline" onClick={() => void health.refetch()}>
                {t("common.retry")}
              </Button>
            </div>
          ) : (
            <form className="space-y-5" aria-labelledby="auth-title" onSubmit={handleSubmit}>
              <div className="space-y-2">
                <label className="block text-sm font-medium" htmlFor="auth-username">
                  {t("common.username")}
                </label>
                <Input
                  id="auth-username"
                  name="username"
                  autoComplete="username"
                  autoFocus
                  className="h-11 shadow-none"
                  value={username}
                  onChange={(event) => setUsername(event.target.value)}
                />
                {activeMode !== "login" && (
                  <p className="text-xs leading-5 text-muted-foreground">
                    {t("common.363LettersNumbersUnderscoresHyphensOrDots")}
                  </p>
                )}
              </div>
              <div className="space-y-2">
                <label className="block text-sm font-medium" htmlFor="auth-password">
                  {t("common.password")}
                </label>
                <Input
                  id="auth-password"
                  name="password"
                  autoComplete={activeMode === "login" ? "current-password" : "new-password"}
                  className="h-11 shadow-none"
                  type="password"
                  value={password}
                  onChange={(event) => setPassword(event.target.value)}
                />
                {activeMode !== "login" && (
                  <p className="text-xs leading-5 text-muted-foreground">
                    {t("common.useALongUniquePasswordAimFor8")}
                  </p>
                )}
              </div>
              {activeMode !== "login" && (
                <div className="space-y-2">
                  <label className="block text-sm font-medium" htmlFor="auth-confirm">
                    {t("common.confirmPassword")}
                  </label>
                  <Input
                    id="auth-confirm"
                    name="confirm"
                    autoComplete="new-password"
                    className="h-11 shadow-none"
                    type="password"
                    value={confirm}
                    onChange={(event) => setConfirm(event.target.value)}
                  />
                </div>
              )}
              {activeMode === "signup" && (
                <div className="space-y-2">
                  <label className="block text-sm font-medium" htmlFor="auth-signup-code">
                    {t("common.invitationCode")}
                  </label>
                  <Input
                    id="auth-signup-code"
                    name="signupCode"
                    autoComplete="off"
                    className="h-11 shadow-none"
                    required
                    value={signupCode}
                    onChange={(event) => setSignupCode(event.target.value)}
                  />
                </div>
              )}
              {error && (
                <p role="alert" className="break-words text-sm leading-6 text-destructive">
                  {error}
                </p>
              )}
              <Button
                size="lg"
                className="w-full shadow-none"
                disabled={submitting}
                aria-busy={submitting}
                type="submit"
              >
                {submitting && <Loader2 className="size-4 animate-spin" aria-hidden="true" />}
                {activeMode === "install"
                  ? t("common.createOperatorAccount")
                  : activeMode === "signup"
                    ? t("common.createAccount")
                    : t("common.signIn")}
              </Button>
              {!setupRequired && (
                <div className="text-center text-sm leading-6 text-muted-foreground">
                  {activeMode === "login" ? (
                    health.data?.signup_enabled === false ? (
                      t("common.registrationIsCurrentlyClosed")
                    ) : (
                      <>
                        {t("common.haveAnInvitation")}{" "}
                        <button
                          className="rounded-sm font-medium text-foreground underline underline-offset-4 outline-none hover:text-primary focus-visible:ring-2 focus-visible:ring-ring"
                          type="button"
                          onClick={() => switchMode("signup")}
                        >
                          {t("common.signUp")}
                        </button>
                      </>
                    )
                  ) : (
                    <>
                      {t("common.alreadyRegistered")}{" "}
                      <button
                        className="rounded-sm font-medium text-foreground underline underline-offset-4 outline-none hover:text-primary focus-visible:ring-2 focus-visible:ring-ring"
                        type="button"
                        onClick={() => switchMode("login")}
                      >
                        {t("common.signIn")}
                      </button>
                    </>
                  )}
                </div>
              )}
            </form>
          )}

          {health.isSuccess && (
            <p className="mt-8 flex items-start gap-2 text-xs leading-5 text-muted-foreground">
              <Info className="mt-0.5 size-3.5 shrink-0" aria-hidden="true" />
              {t("common.thisBrowserRemembersYourSignIn")}
            </p>
          )}
        </section>
      </main>
    </div>
  );
}
