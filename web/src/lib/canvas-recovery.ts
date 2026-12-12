import { getAuthSnapshot } from "./auth";
import type { CanvasDocument } from "./canvas";

export interface CanvasDraft {
  key: string;
  account: string;
  session: string;
  document: CanvasDocument;
  base: CanvasDocument;
  updated_at: number;
}

export class CanvasRecovery {
  private generation = 0;
  private readonly client: string;
  constructor(private readonly session: string) {
    let client: string = crypto.randomUUID();
    try {
      client = sessionStorage.getItem("morph.canvas.tab") ?? client;
      sessionStorage.setItem("morph.canvas.tab", client);
    } catch {
      /* IndexedDB recovery can still work when session storage is blocked. */
    }
    this.client = client;
  }
  private async database(): Promise<IDBDatabase | null> {
    if (typeof indexedDB === "undefined") return null;
    return new Promise((resolve, reject) => {
      let blocked = false;
      const opening = indexedDB.open("morph.canvas.recovery", 2);
      opening.onupgradeneeded = () => {
        const store = opening.result.objectStoreNames.contains("drafts")
          ? opening.transaction?.objectStore("drafts")
          : opening.result.createObjectStore("drafts", { keyPath: "key" });
        if (store && !store.indexNames.contains("session"))
          store.createIndex("session", ["account", "session"]);
      };
      opening.onsuccess = () => {
        if (blocked) opening.result.close();
        else resolve(opening.result);
      };
      opening.onerror = () => reject(opening.error);
      opening.onblocked = () => {
        blocked = true;
        reject(new Error("Close older tabs to open canvas recovery storage."));
      };
    });
  }
  private identity() {
    const account = getAuthSnapshot().username ?? "";
    return { account, key: JSON.stringify([account, this.session, this.client]) };
  }
  async read(): Promise<CanvasDraft | null> {
    const database = await this.database();
    if (!database) return null;
    try {
      const { key, account } = this.identity();
      return await new Promise((resolve, reject) => {
        const request = database
          .transaction("drafts")
          .objectStore("drafts")
          .index("session")
          .getAll(IDBKeyRange.only([account, this.session]));
        request.onsuccess = () => {
          const drafts = (request.result as CanvasDraft[])
            .filter(
              (draft) =>
                draft.account === account &&
                draft.session === this.session &&
                Date.now() - draft.updated_at < 30 * 86400000,
            )
            .sort((left, right) => right.updated_at - left.updated_at);
          resolve(drafts.find((draft) => draft.key === key) ?? drafts[0] ?? null);
        };
        request.onerror = () => reject(request.error);
      });
    } finally {
      database.close();
    }
  }
  async write(document: CanvasDocument, base: CanvasDocument, dirty: boolean) {
    if (typeof indexedDB === "undefined") return;
    const generation = ++this.generation;
    const identity = this.identity();
    const database = await this.database();
    if (!database) return;
    try {
      if (generation !== this.generation) return;
      const { key, account } = identity;
      if (!account || this.identity().account !== account) return;
      await new Promise<void>((resolve, reject) => {
        const transaction = database.transaction("drafts", "readwrite");
        const store = transaction.objectStore("drafts");
        if (dirty)
          store.put({
            key,
            account,
            session: this.session,
            document,
            base,
            updated_at: Date.now(),
          });
        else store.delete(key);
        const existing = store.index("session").getAll(IDBKeyRange.only([account, this.session]));
        existing.onsuccess = () => {
          const drafts = (existing.result as CanvasDraft[]).sort(
            (left, right) => right.updated_at - left.updated_at,
          );
          for (const [index, draft] of drafts.entries())
            if (
              draft.key !== key &&
              (index >= 10 || Date.now() - draft.updated_at >= 30 * 86400000)
            )
              store.delete(draft.key);
        };
        transaction.oncomplete = () => resolve();
        transaction.onerror = () => reject(transaction.error);
        transaction.onabort = () => reject(transaction.error);
      });
    } finally {
      database.close();
    }
  }
}
