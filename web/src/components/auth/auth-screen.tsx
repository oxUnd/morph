import { useQuery, useQueryClient } from "@tanstack/react-query";
import { Info, Loader2 } from "lucide-react";
import { type FormEvent, useState } from "react";
import { BrandLink } from "@/components/brand";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { api } from "@/lib/api";
import { setAuth } from "@/lib/auth";

type Mode = "login" | "signup" | "install";

function errorText(error: unknown): string {
  return error instanceof Error ? error.message : "Something went wrong";
}

export function AuthScreen() {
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
      setError("Username and password are required.");
      return;
    }
    if (activeMode !== "login" && !/^[A-Za-z0-9_.-]{3,63}$/.test(username.trim())) {
      setError("Username must be 3–63 letters, numbers, underscores, hyphens or dots.");
      return;
    }
    if (activeMode !== "login" && new TextEncoder().encode(password).length < 8) {
      setError("Password is too short. Use 8 or more characters.");
      return;
    }
    if ((activeMode === "install" || activeMode === "signup") && password !== confirm) {
      setError("Passwords do not match.");
      return;
    }
    if (activeMode !== "login" && new TextEncoder().encode(password).length > 255) {
      setError("Password must be at most 255 UTF-8 bytes.");
      return;
    }
    if (activeMode === "signup" && !signupCode.trim()) {
      setError("An invitation code is required to create an account.");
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
                ? "Set up Morph"
                : activeMode === "signup"
                  ? "Create your account"
                  : "Sign in"}
            </h1>
            <p className="mt-2 text-sm leading-6 text-muted-foreground">
              {activeMode === "install"
                ? "Create the first administrator account to get started."
                : activeMode === "signup"
                  ? "Use your invitation to join this workspace."
                  : "Continue to your workspace."}
            </p>
          </header>

          {health.isPending ? (
            <div
              role="status"
              className="flex items-center gap-2 py-6 text-sm text-muted-foreground"
            >
              <Loader2 className="size-4 animate-spin" aria-hidden="true" />
              Connecting to Morph…
            </div>
          ) : health.isError ? (
            <div role="alert" className="space-y-3 text-sm leading-6">
              <p className="font-medium text-destructive">Could not connect to Morph</p>
              <p className="break-words text-muted-foreground">{errorText(health.error)}</p>
              <Button variant="outline" onClick={() => void health.refetch()}>
                Retry
              </Button>
            </div>
          ) : (
            <form className="space-y-5" aria-labelledby="auth-title" onSubmit={handleSubmit}>
              <div className="space-y-2">
                <label className="block text-sm font-medium" htmlFor="auth-username">
                  Username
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
                    3–63 letters, numbers, underscores, hyphens or dots.
                  </p>
                )}
              </div>
              <div className="space-y-2">
                <label className="block text-sm font-medium" htmlFor="auth-password">
                  Password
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
                    Use a long, unique password. Aim for 8 or more characters.
                  </p>
                )}
              </div>
              {activeMode !== "login" && (
                <div className="space-y-2">
                  <label className="block text-sm font-medium" htmlFor="auth-confirm">
                    Confirm password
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
                    Invitation code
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
                  ? "Create operator account"
                  : activeMode === "signup"
                    ? "Create account"
                    : "Sign in"}
              </Button>
              {!setupRequired && (
                <div className="text-center text-sm leading-6 text-muted-foreground">
                  {activeMode === "login" ? (
                    health.data?.signup_enabled === false ? (
                      "Registration is currently closed."
                    ) : (
                      <>
                        Have an invitation?{" "}
                        <button
                          className="rounded-sm font-medium text-foreground underline underline-offset-4 outline-none hover:text-primary focus-visible:ring-2 focus-visible:ring-ring"
                          type="button"
                          onClick={() => switchMode("signup")}
                        >
                          Sign up
                        </button>
                      </>
                    )
                  ) : (
                    <>
                      Already registered?{" "}
                      <button
                        className="rounded-sm font-medium text-foreground underline underline-offset-4 outline-none hover:text-primary focus-visible:ring-2 focus-visible:ring-ring"
                        type="button"
                        onClick={() => switchMode("login")}
                      >
                        Sign in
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
              This browser remembers your sign-in
            </p>
          )}
        </section>
      </main>
    </div>
  );
}
