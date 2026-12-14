import { createServer } from "node:http";
import { WebSocketServer } from "ws";
import { awareness, editRequest, hello } from "../src/lib/canvas-wire";
import { Client, Room } from "./room";

const origin = new URL(process.env.MORPH_CANVAS_ORIGIN ?? "http://127.0.0.1:5173").origin;
const port = Number(process.env.MORPH_CANVAS_PORT ?? 5184);
const rooms = new Map<string, Room>();
const server = createServer((req, res) => {
  res.writeHead(req.url === "/health" ? 200 : 404);
  res.end();
});
const sockets = new WebSocketServer({
  noServer: true,
  maxPayload: 9 * 1024 * 1024,
  perMessageDeflate: {
    serverNoContextTakeover: true,
    clientNoContextTakeover: true,
    threshold: 4096,
    concurrencyLimit: 4,
  },
});
server.on("upgrade", (req, socket, head) => {
  try {
    const from = new URL(req.headers.origin ?? "");
    if (
      req.url !== "/api/canvas/live" ||
      from.host !== req.headers.host ||
      !["http:", "https:"].includes(from.protocol) ||
      sockets.clients.size >= 512
    ) {
      socket.destroy();
      return;
    }
    sockets.handleUpgrade(req, socket, head, (ws) => sockets.emit("connection", ws, req));
  } catch {
    socket.destroy();
  }
});
sockets.on("connection", (socket) => {
  let client: Client | undefined;
  let room: Room | undefined;
  let alive = true;
  let budget = 90;
  let edits = 0;
  const auth = setTimeout(() => socket.close(4401), 10000);
  const limit = setInterval(() => {
    budget = 90;
    edits = 0;
  }, 1000);
  const ping = setInterval(() => {
    if (!alive) {
      socket.terminate();
      return;
    }
    if (socket.readyState === 1) {
      alive = false;
      socket.ping();
    }
  }, 15000);
  socket.on("pong", () => {
    alive = true;
  });
  socket.on("close", () => {
    clearTimeout(auth);
    clearInterval(limit);
    clearInterval(ping);
    if (client) room?.leave(client);
  });
  socket.on("error", () => socket.terminate());
  socket.on("message", (data, binary) => {
    if (binary || --budget < 0 || (!client && data.toString().length > 8192)) {
      socket.close(1008);
      return;
    }
    try {
      const message = JSON.parse(data.toString());
      if (!client) {
        const join = hello.parse(message);
        clearTimeout(auth);
        client = new Client(socket, join, origin);
        room = rooms.get(join.session);
        if (!room) {
          if (rooms.size >= 512) {
            socket.close(1013);
            return;
          }
          room = new Room(() => rooms.delete(join.session));
          rooms.set(join.session, room);
        }
        room.join(client);
      } else if (message.type === "presence") {
        room?.presence(client, message.value === null ? null : awareness.parse(message.value));
      } else if (++edits <= 12) room?.edit(client, editRequest.parse(message));
      else socket.close(1008);
    } catch {
      socket.close(1008);
    }
  });
});
server.listen(port, "127.0.0.1", () =>
  console.log("Canvas relay listening on loopback port", port),
);
