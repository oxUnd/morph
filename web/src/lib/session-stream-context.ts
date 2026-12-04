import { createContext } from "react";
import type { SessionStreams } from "./session-streams";

export const SessionStreamContext = createContext<SessionStreams | null>(null);
