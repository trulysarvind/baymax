import { readFile } from "node:fs/promises";
import { createServer } from "node:https";
import { createServer as createLoopbackServer } from "node:http";
import { isIPv4 } from "node:net";
import { randomBytes } from "node:crypto";
import { createAgora, sessionLimitSeconds } from "./agora.mjs";
import { createEvidence } from "./evidence.mjs";
import { profiles } from "./profiles.mjs";

const deskOrigin = "http://127.0.0.1:8765";
const deskPhotoPort = 8766;
const draftLifetimeMs = 15 * 60_000;
const maxDraftChars = 2000;

const agora = createAgora({
  appId: process.env.AGORA_APP_ID,
  certificate: process.env.AGORA_APP_CERTIFICATE,
});

if (process.argv[2] === "--verify") {
  const modes = process.argv[3] ? [process.argv[3]] : Object.keys(profiles);
  for (const mode of modes) {
    const session = await agora.start(mode);
    await agora.stop(session);
    console.log(mode + ": Agora accepted start and stop.");
  }
} else {
  await serveDevice();
}

async function serveDevice() {
  const host = process.env.TULI_VOICE_HOST;
  const board = process.env.TULI_DEVICE_IP;
  const port = Number(process.env.TULI_VOICE_PORT ?? 8743);
  if (!isIPv4(host) || !isIPv4(board) || !Number.isInteger(port) || port < 1024 || port > 65535) {
    throw new Error("Set TULI_VOICE_HOST, TULI_DEVICE_IP and a valid TULI_VOICE_PORT.");
  }
  let active = null;
  let opening = false;
  let latestOfficerDraft = null;
  const evidence = createEvidence({ origin: deskOrigin, address: `127.0.0.1:${deskPhotoPort}`, send });

  async function captureOfficerDraft(session) {
    try {
      const history = await agora.history(session);
      if (!Array.isArray(history?.contents)) return;
      const turns = history.contents
        .filter((turn) => turn?.role === "user" && typeof turn.content === "string")
        .map((turn) => turn.content.trim())
        .filter(Boolean);
      const text = turns.join("\n").slice(0, maxDraftChars).trim();
      if (text) {
        latestOfficerDraft = {
          id: session.draftId,
          text,
          recordedAt: new Date().toISOString(),
          source: "Mosaico officer speech",
        };
        console.log("Officer draft ready for review.");
      }
    } catch (error) {
      console.error("Officer draft retrieval failed:", error.message);
    }
  }

  function closeSession(session) {
    if (!session.closing) {
      clearTimeout(session.deadline);
      session.closing = Promise.resolve().then(async () => {
        if (session.draftId) await captureOfficerDraft(session);
        await agora.stop(session);
      }).catch((error) => {
        console.error("Agora stop request failed:", error.message);
      }).finally(() => {
        if (active === session) active = null;
      });
    }
    return session.closing;
  }

  function send(response, status, payload) {
    response.writeHead(status, { "content-type": "application/json", "cache-control": "no-store" });
    response.end(JSON.stringify(payload));
  }

  async function readBody(request) {
    let text = "";
    for await (const chunk of request.setEncoding("utf8")) {
      text += chunk;
      if (text.length > 512) throw new Error("Request too large.");
    }
    return JSON.parse(text);
  }

  const server = createServer({
    key: await readFile(process.env.TULI_TLS_KEY),
    cert: await readFile(process.env.TULI_TLS_CERT),
    minVersion: "TLSv1.2",
    requestTimeout: 15_000,
  }, async (request, response) => {
    if (request.socket.remoteAddress !== board) {
      send(response, 403, { error: "Device address not allowed" });
      return;
    }
    if (request.method === "POST" && request.url === "/evidence") {
      await evidence.receive(request, response);
      return;
    }
    if (request.method !== "POST" || !["/voice/start", "/voice/stop"].includes(request.url)) {
      send(response, 404, { error: "Unknown route" });
      return;
    }
    let body;
    try {
      body = await readBody(request);
    } catch {
      send(response, 400, { error: "Invalid JSON" });
      return;
    }
    if (request.url === "/voice/stop") {
      if (active?.handle && active.handle === body?.handle) {
        await closeSession(active);
      }
      send(response, 200, {});
      return;
    }
    if (!Object.hasOwn(profiles, body?.mode)) {
      send(response, 400, { error: "Choose a voice mode" });
      return;
    }
    if (opening) {
      send(response, 409, { error: "A session is already starting" });
      return;
    }
    opening = true;
    try {
      // A power cycle can prevent the board from sending its previous stop request.
      if (active) await closeSession(active);
      const captureDraft = body.mode === "officer" && body.captureDraft === true;
      const { agentId, ...transport } = await agora.start(body.mode, captureDraft);
      const handle = randomBytes(24).toString("hex");
      const session = { handle, agentId, channel: transport.channel,
        draftId: captureDraft ? randomBytes(12).toString("hex") : null };
      if (captureDraft) latestOfficerDraft = null;
      active = session;
      session.deadline = setTimeout(() => void closeSession(session), sessionLimitSeconds * 1000);
      console.log(body.mode + ": voice session opened.");
      send(response, 200, { ...transport, handle, maxSeconds: sessionLimitSeconds });
    } catch (error) {
      active = null;
      console.error("Agora start request failed:", error.message);
      send(response, 502, { error: "Agora could not open this voice session" });
    } finally {
      opening = false;
    }
  });
  const desk = createLoopbackServer(async (request, response) => {
    if (request.method !== "GET" || request.url !== "/officer-note") {
      evidence.read(request, response);
      return;
    }
    if (request.headers.host !== `127.0.0.1:${deskPhotoPort}` || request.headers.origin !== deskOrigin) {
      send(response, 403, { error: "Open Record Desk on the laptop" });
      return;
    }
    response.setHeader("Access-Control-Allow-Origin", deskOrigin);
    response.setHeader("Vary", "Origin");
    if (active?.draftId && active.closing) await active.closing;
    if (latestOfficerDraft && Date.now() - Date.parse(latestOfficerDraft.recordedAt) >= draftLifetimeMs) {
      latestOfficerDraft = null;
    }
    if (latestOfficerDraft) {
      send(response, 200, latestOfficerDraft);
    } else {
      send(response, 404, { error: "No officer discussion draft ready" });
    }
  });
  desk.listen(deskPhotoPort, "127.0.0.1", () => console.log("Tuli Record Desk photo link ready."));
  server.listen(port, host, () => console.log("Tuli voice service ready for the board."));
}
