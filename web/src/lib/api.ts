import { apiMessage, diagnostic, msg } from "@/i18n";
import type {
  CreateInvitations,
  CurrentUser,
  Invitation,
  InvitationUse,
  ManagedUser,
  Page,
  TokenUsageFilter,
  TokenUsagePage,
} from "@/types/admin";
import type { AgentEventSnapshot, SessionAgent } from "@/types/agents";
import type {
  ActionResponse,
  ArtifactListResponse,
  CreateSessionResponse,
  HealthResponse,
  LoginResponse,
  MessageListResponse,
  ResponseRating,
  SessionListResponse,
  SessionSummary,
} from "@/types/api";
import { clearAuth, getToken } from "./auth";
import type { CanvasDocument, CanvasResponse } from "./canvas";
import {
  type CanvasResource,
  type CanvasRunRequest,
  type CanvasRunState,
  canvasSignal,
} from "./canvas-resources";
import {
  type FileCatalog,
  type FileJob,
  type FileListing,
  type FileReference,
  fileQuery,
  type ManagedFile,
  type ManagerState,
  type MediaInfo,
  type UploadSpec,
  type UploadStatus,
} from "./files";
import type { InputResource } from "./input-resources";
import type { ProcessJob } from "./jobs";
import { captureName, type VideoClip } from "./media-selection";
import type { SharedResponse, ShareLink } from "./shares";

const API_BASE = (import.meta.env.VITE_API_BASE ?? "").replace(/\/$/, "");

export class ApiError extends Error {
  readonly status: number;
  readonly body: string;

  constructor(status: number, message: string, body = "") {
    super(message);
    this.name = "ApiError";
    this.status = status;
    this.body = body;
  }
}

export function isApiError(error: unknown): error is ApiError {
  return error instanceof ApiError;
}

export function errorMessage(error: unknown): string {
  if (error instanceof ApiError) return apiMessage(error.message);
  if (error instanceof Error) return diagnostic(error.message);
  return String(error);
}

function buildUrl(path: string): string {
  return `${API_BASE}${path}`;
}

async function readResponse(response: Response): Promise<string> {
  const text = await response.text();
  return text;
}

function messageFromBody(body: string, fallback: string): string {
  if (!body) return fallback;
  try {
    const parsed = JSON.parse(body) as { error?: unknown; message?: unknown };
    if (typeof parsed.message === "string" && parsed.message) return parsed.message;
    if (typeof parsed.error === "string" && parsed.error) return parsed.error;
  } catch {
    /* plain text */
  }
  return body.length > 240 ? `${body.slice(0, 240)}…` : body;
}

async function request<T>(
  path: string,
  init: RequestInit = {},
  options: { auth?: boolean } = {},
): Promise<T> {
  const headers = new Headers(init.headers);
  headers.set("Accept", "application/json");
  const token = options.auth !== false ? getToken() : null;
  if (token) headers.set("Authorization", `Bearer ${token}`);
  if (init.body !== undefined && !headers.has("Content-Type")) {
    headers.set("Content-Type", "application/json");
  }
  const response = await fetch(buildUrl(path), { ...init, headers });
  const body = await readResponse(response);
  if (!response.ok) {
    if (response.status === 401 && options.auth !== false && getToken() === token) clearAuth();
    throw new ApiError(response.status, messageFromBody(body, response.statusText), body);
  }
  if (!body) return undefined as T;
  try {
    return JSON.parse(body) as T;
  } catch {
    throw new ApiError(response.status, msg("common.serverReturnedInvalidJSON"), body);
  }
}

function jsonBody(value: unknown): string {
  return JSON.stringify(value);
}

function base64Utf8(value: string): string {
  const bytes = new TextEncoder().encode(value);
  let binary = "";
  for (const byte of bytes) binary += String.fromCharCode(byte);
  return btoa(binary);
}

export const api = {
  health(): Promise<HealthResponse> {
    return request<HealthResponse>("/api/health", { method: "GET" }, { auth: false });
  },

  async login(username: string, password: string): Promise<LoginResponse> {
    const response = await fetch(buildUrl("/api/login"), {
      method: "POST",
      headers: {
        Authorization: `Basic ${base64Utf8(`${username}:${password}`)}`,
        Accept: "application/json",
      },
    });
    const body = await readResponse(response);
    if (!response.ok) {
      throw new ApiError(response.status, messageFromBody(body, response.statusText), body);
    }
    return JSON.parse(body) as LoginResponse;
  },

  async install(username: string, password: string) {
    return request<{ user_id: string; username: string; role: string }>("/api/install", {
      method: "POST",
      body: jsonBody({ username, password }),
    });
  },

  async signup(username: string, password: string, invitationCode: string) {
    return request<{ user_id: string; username: string; role: string }>("/api/signup", {
      method: "POST",
      body: jsonBody({ username, password, invitation_code: invitationCode }),
    });
  },

  skills(signal?: AbortSignal) {
    return request<{
      skills: {
        name: string;
        description: string;
        enabled: boolean;
        allow_implicit_invocation: boolean;
      }[];
    }>("/api/skills", { signal });
  },

  me(): Promise<CurrentUser> {
    return request<CurrentUser>("/api/me");
  },
  adminUsers(offset = 0): Promise<Page<ManagedUser>> {
    return request<Page<ManagedUser>>(`/api/admin/users?offset=${offset}`);
  },
  adminUsage(offset = 0, filter?: TokenUsageFilter): Promise<TokenUsagePage> {
    const query = new URLSearchParams({ offset: String(offset) });
    if (filter) {
      query.set("year", String(filter.year));
      if (filter.from && filter.to) {
        query.set("from", String(Date.parse(`${filter.from}T00:00:00Z`) / 1000));
        query.set("until", String(Date.parse(`${filter.to}T00:00:00Z`) / 1000 + 86400));
      }
    }
    return request<TokenUsagePage>(`/api/admin/usage?${query}`);
  },
  updateUser(
    userId: string,
    changes: { role: CurrentUser["role"]; disabled: boolean },
  ): Promise<void> {
    return request<void>(`/api/admin/users/${encodeURIComponent(userId)}`, {
      method: "PATCH",
      body: jsonBody(changes),
    });
  },
  invitations(offset = 0): Promise<Page<Invitation>> {
    return request<Page<Invitation>>(`/api/admin/invitations?offset=${offset}`);
  },
  createInvitations(
    settings: CreateInvitations,
  ): Promise<{ items: (Invitation & { code: string })[] }> {
    return request("/api/admin/invitations", { method: "POST", body: jsonBody(settings) });
  },
  setInvitationEnabled(id: string, enabled: boolean): Promise<void> {
    return request<void>(`/api/admin/invitations/${encodeURIComponent(id)}`, {
      method: "PATCH",
      body: jsonBody({ enabled }),
    });
  },
  invitationUses(id: string, offset = 0): Promise<Page<InvitationUse>> {
    return request<Page<InvitationUse>>(
      `/api/admin/invitations/${encodeURIComponent(id)}/uses?offset=${offset}`,
    );
  },

  logout(): Promise<void> {
    return request<void>("/api/logout", { method: "POST" }).catch(() => undefined);
  },

  listSessions(offset = 0, signal?: AbortSignal, search = ""): Promise<SessionListResponse> {
    const filter = search ? `limit=50&q=${encodeURIComponent(search)}` : "limit=100";
    const page = offset ? `&offset=${offset}` : "";
    return request<SessionListResponse>(`/api/sessions?${filter}${page}`, { signal });
  },

  getSession(sessionId: string, signal?: AbortSignal): Promise<SessionSummary> {
    return request(`/api/sessions/${encodeURIComponent(sessionId)}`, { signal });
  },

  listCanvas(sessionId: string): Promise<CanvasResponse> {
    return request(`/api/canvas/${encodeURIComponent(sessionId)}`, { signal: canvasSignal() });
  },

  copyCanvasFiles(
    sessionId: string,
    sourceSession: string,
    files: { id: string; source_id?: string; file: ManagedFile }[],
  ): Promise<{ id: string; file: ManagedFile }[]> {
    return request(`/api/canvas/${encodeURIComponent(sessionId)}/clipboard/files`, {
      method: "POST",
      body: JSON.stringify({ source_session: sourceSession, files }),
    });
  },

  canvasResources<T = { name?: string; document?: CanvasDocument; references_cleared?: boolean }>(
    sessionId: string,
    kind: string,
  ): Promise<{ items: CanvasResource<T>[] }> {
    return request(`/api/canvas/${encodeURIComponent(sessionId)}/resources/${kind}`, {
      signal: canvasSignal(),
    });
  },
  canvasResource<T = { name?: string; document?: CanvasDocument; references_cleared?: boolean }>(
    sessionId: string,
    kind: string,
    id: string,
  ): Promise<CanvasResource<T>> {
    return request(
      `/api/canvas/${encodeURIComponent(sessionId)}/resources/${kind}/${encodeURIComponent(id)}`,
      { signal: canvasSignal() },
    );
  },
  putCanvasResource<T>(
    sessionId: string,
    kind: string,
    id: string,
    revision: string,
    value: T,
  ): Promise<CanvasResource<T>> {
    return request(
      `/api/canvas/${encodeURIComponent(sessionId)}/resources/${kind}/${encodeURIComponent(id)}`,
      {
        method: "PUT",
        headers: { "If-Match": revision },
        body: jsonBody(value),
        signal: canvasSignal(),
      },
    );
  },
  removeCanvasResource(
    sessionId: string,
    kind: string,
    id: string,
    revision: string,
  ): Promise<void> {
    return request(
      `/api/canvas/${encodeURIComponent(sessionId)}/resources/${kind}/${encodeURIComponent(id)}`,
      {
        method: "DELETE",
        headers: { "If-Match": revision },
        signal: canvasSignal(),
      },
    );
  },
  canvasRun(
    sessionId: string,
    id: string,
    signal?: AbortSignal,
  ): Promise<CanvasResource<CanvasRunState>> {
    return request(`/api/canvas/${encodeURIComponent(sessionId)}/runs/${encodeURIComponent(id)}`, {
      signal: canvasSignal(signal),
    });
  },
  canvasRuns(sessionId: string): Promise<{ items: CanvasResource<CanvasRunState>[] }> {
    return request(`/api/canvas/${encodeURIComponent(sessionId)}/runs`, { signal: canvasSignal() });
  },
  canvasModels(sessionId: string): Promise<{
    video_depth_available?: boolean;
    model_catalog: Record<
      "text" | "image" | "video" | "audio",
      {
        key: string;
        model: string;
        provider: string;
        adapter: string;
        configured: boolean;
        seed: boolean;
        estimated_cost: number | null;
        estimated_credits: number | null;
        controls?: {
          supports_edit?: boolean;
          supports_mask?: boolean;
          max_reference_images?: number;
          max_reference_videos?: number;
          max_reference_audios?: number;
          max_total_references?: number;
          reference_video_min_seconds?: number;
          reference_video_max_seconds?: number;
          reference_video_total_seconds?: number;
          reference_video_edit_min_seconds?: number;
          reference_audio_min_seconds?: number;
          reference_audio_max_seconds?: number;
          reference_audio_total_seconds?: number;
          supports_background?: boolean;
          sizes: { value: string; label: string }[];
          ratios?: string[];
          default_size: string;
          durations: number[];
          duration_mode: "none" | "exact" | "target";
          default_duration: number;
          min_duration: number;
          max_duration: number;
        };
      }[]
    >;
    media: {
      modality: string;
      model: string;
      provider: string;
      adapter: string;
      seed: boolean;
      estimated_cost: number | null;
      estimated_credits: number | null;
      estimate_unit: string;
    }[];
  }> {
    return request(`/api/canvas/${encodeURIComponent(sessionId)}/models`, {
      signal: canvasSignal(),
    });
  },
  runCanvas(
    sessionId: string,
    value: CanvasRunRequest,
    signal?: AbortSignal,
  ): Promise<CanvasResource<CanvasRunState>> {
    return request(`/api/canvas/${encodeURIComponent(sessionId)}/runs`, {
      method: "POST",
      body: jsonBody(value),
      signal: canvasSignal(signal),
    });
  },
  cancelCanvasRun(
    sessionId: string,
    id: string,
    nodeId?: string,
  ): Promise<CanvasResource<CanvasRunState>> {
    return request(
      `/api/canvas/${encodeURIComponent(sessionId)}/runs/${encodeURIComponent(id)}/cancel`,
      {
        method: "POST",
        ...(nodeId ? { body: jsonBody({ node_id: nodeId }) } : {}),
        signal: canvasSignal(),
      },
    );
  },

  saveCanvasOperation(
    sessionId: string,
    document: CanvasDocument,
    revision: string,
    id: string,
    delta: unknown,
  ): Promise<{ id: string; revision: string; seq: number; replayed: boolean }> {
    return request(`/api/canvas/${encodeURIComponent(sessionId)}`, {
      method: "PUT",
      headers: { "If-Match": revision },
      body: jsonBody({ document, operation: { id, delta } }),
      signal: canvasSignal(),
    });
  },

  createCanvas(
    sessionId: string,
    document: CanvasDocument,
  ): Promise<{ id: string; revision: string }> {
    return request(`/api/canvas/${encodeURIComponent(sessionId)}`, {
      method: "PUT",
      headers: { "If-Match": "0" },
      body: jsonBody(document),
      signal: canvasSignal(),
    });
  },

  saveCanvas(
    sessionId: string,
    _nodeId: string,
    document: CanvasDocument,
    revision = "0",
  ): Promise<{ id: string; revision: string }> {
    return request(`/api/canvas/${encodeURIComponent(sessionId)}`, {
      method: "PUT",
      headers: { "If-Match": revision },
      body: jsonBody(document),
      signal: canvasSignal(),
    });
  },

  canvasMember(sessionId: string, username: string, role: string): Promise<void> {
    return request(`/api/canvas/${encodeURIComponent(sessionId)}/members`, {
      method: "POST",
      body: jsonBody({ username, role }),
    });
  },
  canvasComment(sessionId: string, item_id: string, text: string): Promise<void> {
    return request(`/api/canvas/${encodeURIComponent(sessionId)}/comments`, {
      method: "POST",
      body: jsonBody({ item_id, text }),
    });
  },
  sharedCanvases(): Promise<{ items: { id: string; role: string }[] }> {
    return request("/api/canvases/shared");
  },
  async canvasFile(sessionId: string, itemId: string, signal?: AbortSignal): Promise<Blob> {
    const headers = new Headers();
    const token = getToken();
    if (token) headers.set("Authorization", `Bearer ${token}`);
    const response = await fetch(
      buildUrl(`/api/canvas/${encodeURIComponent(sessionId)}/files/${encodeURIComponent(itemId)}`),
      { headers, signal },
    );
    if (!response.ok) throw new ApiError(response.status, msg("canvas.canvasFileUnavailable"));
    return response.blob();
  },

  listJobs(sessionId: string): Promise<ProcessJob[]> {
    return request(`/api/sessions/${encodeURIComponent(sessionId)}/jobs`);
  },

  listAgents(sessionId: string): Promise<{ agents: SessionAgent[] }> {
    return request(`/api/sessions/${encodeURIComponent(sessionId)}/agents`);
  },

  agentEvents(sessionId: string, agentId: string): Promise<AgentEventSnapshot> {
    return request(
      `/api/sessions/${encodeURIComponent(sessionId)}/agents/events?${new URLSearchParams({ agent_id: agentId })}`,
    );
  },

  readJob(sessionId: string, processId: string): Promise<ProcessJob> {
    return request(
      `/api/sessions/${encodeURIComponent(sessionId)}/jobs/${encodeURIComponent(processId)}`,
    );
  },

  createSession(name?: string): Promise<CreateSessionResponse> {
    return request<CreateSessionResponse>("/api/sessions", {
      method: "POST",
      body: jsonBody({ name, model: "default" }),
    });
  },

  deleteSession(sessionId: string): Promise<void> {
    return request<void>(`/api/sessions/${encodeURIComponent(sessionId)}`, { method: "DELETE" });
  },

  renameSession(sessionId: string, name: string): Promise<void> {
    return request<void>(`/api/sessions/${encodeURIComponent(sessionId)}`, {
      method: "PATCH",
      body: jsonBody({ name }),
    });
  },

  listMessages(
    sessionId: string,
    limit = 100,
    before?: number,
    signal?: AbortSignal,
  ): Promise<MessageListResponse> {
    const query = new URLSearchParams({ limit: String(limit) });
    if (before !== undefined) query.set("before", String(before));
    return request<MessageListResponse>(
      `/api/sessions/${encodeURIComponent(sessionId)}/messages?${query}`,
      { signal },
    );
  },

  listArtifacts(
    sessionId: string,
    offset = 0,
    signal?: AbortSignal,
  ): Promise<ArtifactListResponse> {
    return request(
      `/api/sessions/${encodeURIComponent(sessionId)}/artifacts?limit=50&offset=${offset}`,
      { signal },
    );
  },

  listMentionFiles(
    sessionId: string,
    cursor: { uploads: number; artifacts: number } | undefined,
    signal: AbortSignal,
  ): Promise<{ items: ManagedFile[]; uploads: number; artifacts: number; has_more: boolean }> {
    const query = new URLSearchParams({
      uploads: String(cursor?.uploads ?? 0),
      artifacts: String(cursor?.artifacts ?? 0),
    });
    return request(`/api/sessions/${encodeURIComponent(sessionId)}/files/mentions?${query}`, {
      signal,
    });
  },

  listFileMessages(
    sessionId: string,
    before?: number,
    signal?: AbortSignal,
  ): Promise<MessageListResponse> {
    const query = new URLSearchParams({ limit: "50", file_refs: "1" });
    if (before !== undefined) query.set("before", String(before));
    return request(`/api/sessions/${encodeURIComponent(sessionId)}/messages?${query}`, { signal });
  },

  setResponseFeedback(
    sessionId: string,
    responseId: string,
    rating: ResponseRating,
  ): Promise<{ rating: ResponseRating }> {
    return request(
      `/api/sessions/${encodeURIComponent(sessionId)}/responses/${encodeURIComponent(responseId)}/feedback`,
      { method: "PUT", body: jsonBody({ rating }) },
    );
  },

  responseShare(sessionId: string, responseId: string): Promise<ShareLink | null> {
    return request(
      `/api/sessions/${encodeURIComponent(sessionId)}/responses/${encodeURIComponent(responseId)}/share`,
    );
  },

  createResponseShare(
    sessionId: string,
    responseId: string,
    files: FileReference[],
  ): Promise<ShareLink> {
    return request(
      `/api/sessions/${encodeURIComponent(sessionId)}/responses/${encodeURIComponent(responseId)}/share`,
      {
        method: "POST",
        body: jsonBody({ files }),
      },
    );
  },

  revokeResponseShare(sessionId: string, responseId: string): Promise<void> {
    return request(
      `/api/sessions/${encodeURIComponent(sessionId)}/responses/${encodeURIComponent(responseId)}/share`,
      { method: "DELETE" },
    );
  },

  publicShare(id: string, signal?: AbortSignal): Promise<SharedResponse> {
    return request(
      "/api/public/share",
      {
        headers: { Authorization: msg("common.share", { 0: id }) },
        signal,
        credentials: "omit",
        cache: "no-store",
      },
      { auth: false },
    );
  },

  sendTurn(
    sessionId: string,
    prompt: string,
    attachments?: FileReference[],
    titleInput?: string,
    resources?: { uri: string }[],
    canvasCreate = false,
  ): Promise<{ turn_id: string; status: string }> {
    return request<{ turn_id: string; status: string }>(
      `/api/sessions/${encodeURIComponent(sessionId)}/turns`,
      {
        method: "POST",
        body: jsonBody({
          prompt,
          ...(attachments?.length ? { attachments } : {}),
          ...(canvasCreate ? { canvas_create: true } : {}),
          ...(titleInput ? { title_input: titleInput } : {}),
          ...(resources?.length ? { resources } : {}),
        }),
      },
    );
  },

  resolveResource(sessionId: string, uri: string, signal?: AbortSignal): Promise<InputResource> {
    return request(`/api/sessions/${encodeURIComponent(sessionId)}/resources/resolve`, {
      method: "POST",
      body: jsonBody({ uri }),
      signal,
    });
  },

  postAction(
    sessionId: string,
    type: string,
    payload: Record<string, unknown> = {},
  ): Promise<ActionResponse> {
    return request<ActionResponse>(`/api/sessions/${encodeURIComponent(sessionId)}/actions`, {
      method: "POST",
      body: jsonBody({ type, payload }),
    });
  },

  fileTags(sessionId: string, signal?: AbortSignal) {
    return request<FileCatalog>(`/api/sessions/${encodeURIComponent(sessionId)}/files/tags`, {
      signal,
    });
  },
  saveFileTags(sessionId: string, catalog: FileCatalog) {
    return request<FileCatalog>(`/api/sessions/${encodeURIComponent(sessionId)}/files/tags`, {
      method: "POST",
      body: jsonBody(catalog),
    });
  },
  fileState(session: string, signal?: AbortSignal) {
    return request<ManagerState>(`/api/sessions/${encodeURIComponent(session)}/files/state`, {
      signal,
    });
  },
  fileCommand(session: string, command: object) {
    return request<FileJob>(`/api/sessions/${encodeURIComponent(session)}/files/commands`, {
      method: "POST",
      body: jsonBody(command),
    });
  },
  fileJob(session: string, id: string, cancel = false) {
    return request<FileJob>(
      `/api/sessions/${encodeURIComponent(session)}/files/jobs/${id}${cancel ? "/cancel" : ""}`,
      { method: cancel ? "POST" : "GET" },
    );
  },
  beginUpload(session: string, id: string, spec: UploadSpec) {
    return request<UploadStatus>(`/api/sessions/${encodeURIComponent(session)}/files/uploads`, {
      method: "POST",
      body: jsonBody({ ...spec, request_id: id }),
    });
  },
  uploadChunk(
    session: string,
    id: string,
    query: string,
    body?: ArrayBuffer,
    signal?: AbortSignal,
  ) {
    return request<UploadStatus>(
      `/api/sessions/${encodeURIComponent(session)}/files/uploads/${id}?${query}`,
      { method: "POST", headers: { "Content-Type": "application/octet-stream" }, body, signal },
    );
  },
  listFiles(
    sessionId: string,
    reference: FileReference & { snapshot?: string; newest?: boolean },
    offset = 0,
    signal?: AbortSignal,
  ): Promise<FileListing> {
    return request<FileListing>(
      `/api/sessions/${encodeURIComponent(sessionId)}/files?${fileQuery(reference)}${reference.newest ? "&newest=1" : ""}&offset=${offset}${offset ? "&limit=500" : ""}${reference.snapshot ? `&snapshot=${encodeURIComponent(reference.snapshot)}` : ""}`,
      { signal },
    );
  },

  fileMeta(
    sessionId: string,
    reference: FileReference,
    signal?: AbortSignal,
  ): Promise<ManagedFile> {
    return request<ManagedFile>(
      `/api/sessions/${encodeURIComponent(sessionId)}/files/meta?${fileQuery(reference)}`,
      { signal },
    );
  },

  fileMediaInfo(sessionId: string, file: ManagedFile, signal?: AbortSignal): Promise<MediaInfo> {
    return request<MediaInfo>(
      `/api/sessions/${encodeURIComponent(sessionId)}/files/media?${fileQuery(file)}${file.version ? `&version=${encodeURIComponent(file.version)}` : ""}`,
      { signal },
    );
  },

  processMedia(
    sessionId: string,
    settings: { operation?: string; start_time?: number; duration?: number },
    files: ManagedFile[],
    signal: AbortSignal,
  ) {
    return request<ManagedFile>(`/api/sessions/${encodeURIComponent(sessionId)}/files/process`, {
      method: "POST",
      signal,
      body: JSON.stringify({
        ...settings,
        files: files.map(({ root, path, version }) => ({ root, path, version })),
      }),
    });
  },

  uploadFile(sessionId: string, file: File, clip?: VideoClip): Promise<ManagedFile> {
    const query = new URLSearchParams({
      name: clip
        ? captureName(file.name, `clip-${clip.start.toFixed(3)}-${clip.end.toFixed(3)}s`, "mp4")
        : file.name,
    });
    if (clip) {
      query.set("clip_start", String(clip.start));
      query.set("clip_end", String(clip.end));
      for (const key of ["x", "y", "width", "height"] as const)
        query.set(`crop_${key}`, String(clip.crop[key]));
    }
    return request<ManagedFile>(`/api/sessions/${encodeURIComponent(sessionId)}/files?${query}`, {
      method: "POST",
      headers: { "Content-Type": "application/octet-stream" },
      body: file,
    });
  },

  fileStreamUrl(path: string, version?: string): string {
    return buildUrl(`${path}${version ? `&version=${encodeURIComponent(version)}` : ""}`);
  },

  thumbnailUrl(path: string, version: string | undefined, edge: 128 | 256 | 512 | 1024) {
    return `${api.fileStreamUrl(path, version)}&thumbnail=${edge}`;
  },

  fileContentUrl(sessionId: string, reference: FileReference, version?: string): string {
    return api.fileStreamUrl(
      `/api/sessions/${encodeURIComponent(sessionId)}/files/content?${fileQuery(reference)}`,
      version,
    );
  },

  async fileContent(
    sessionId: string,
    reference: FileReference,
    preview = false,
    signal?: AbortSignal,
  ): Promise<Blob> {
    const headers = new Headers();
    const token = getToken();
    if (token) headers.set("Authorization", `Bearer ${token}`);
    const response = await fetch(
      buildUrl(
        `/api/sessions/${encodeURIComponent(sessionId)}/files/content?${fileQuery(reference)}${preview ? "&preview=1" : ""}`,
      ),
      { headers, signal },
    );
    if (!response.ok) {
      if (response.status === 401) clearAuth();
      const body = await response.text();
      throw new ApiError(
        response.status,
        messageFromBody(body, msg("canvas.couldNotLoadFile")),
        body,
      );
    }
    return response.blob();
  },
};
