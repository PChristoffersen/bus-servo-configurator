import { WebSocketServer } from "ws";

const startedAt = Date.now();
const server = new WebSocketServer({
  host: "127.0.0.1",
  port: 4174,
  path: "/ws"
});

server.on("connection", (socket) => {
  socket.on("message", (payload) => {
    if (payload.toString() !== "status") {
      socket.send(JSON.stringify({ type: "error", message: "unsupported message" }));
      return;
    }

    const simulatedHeap = 96_000 + Math.round(Math.sin(Date.now() / 5000) * 1200);
    socket.send(JSON.stringify({
      type: "status",
      uptime_ms: Date.now() - startedAt,
      free_heap_bytes: simulatedHeap
    }));
  });
});

console.log("Local WebSocket mock listening on 127.0.0.1:4174/ws");