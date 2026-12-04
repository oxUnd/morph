import { useQuery } from "@tanstack/react-query";
import { api } from "@/lib/api";
import { useAuth } from "@/lib/auth";

export function useCurrentUser() {
  const auth = useAuth();
  return useQuery({
    queryKey: ["me", auth.username],
    queryFn: () => api.me(),
    enabled: !!auth.token,
    staleTime: 1000,
    refetchInterval: 15_000,
    retry: false,
  });
}
