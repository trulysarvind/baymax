const maxPhotoBytes = 512 * 1024;
const photoType = "image/jpeg";
const contexts = new Set(["wound", "officer"]);

export function createEvidence({ origin, address, send }) {
  let latestPhoto = null;

  async function receive(request, response) {
    if (request.headers["content-type"]?.split(";")[0].trim().toLowerCase() !== photoType) {
      send(response, 415, { error: "Send a JPEG image" });
      return;
    }
    if (Number(request.headers["content-length"]) > maxPhotoBytes) {
      send(response, 413, { error: "Photo is too large" });
      return;
    }

    const chunks = [];
    let bytes = 0;
    try {
      for await (const chunk of request.iterator({ destroyOnReturn: false })) {
        bytes += chunk.length;
        if (bytes > maxPhotoBytes) {
          send(response, 413, { error: "Photo is too large" });
          return;
        }
        chunks.push(chunk);
      }
    } catch {
      if (!response.destroyed) send(response, 400, { error: "Photo upload interrupted" });
      return;
    }

    const data = Buffer.concat(chunks, bytes);
    if (bytes < 5 || data[0] !== 0xff || data[1] !== 0xd8 ||
        data[2] !== 0xff || data[bytes - 2] !== 0xff || data[bytes - 1] !== 0xd9) {
      send(response, 400, { error: "Invalid JPEG" });
      return;
    }
    const receivedAt = new Date().toISOString();
    const header = request.headers["x-tuli-context"];
    const context = contexts.has(header) ? header : "general";
    latestPhoto = { data, receivedAt, context };
    send(response, 200, { receivedAt });
  }

  function read(request, response) {
    if (request.headers.host !== address || request.headers.origin !== origin) {
      send(response, 403, { error: "Open Record Desk on the laptop" });
      return;
    }
    response.setHeader("Access-Control-Allow-Origin", origin);
    response.setHeader("Vary", "Origin");
    if (request.method !== "GET" || request.url !== "/device-photo") {
      send(response, 404, { error: "Unknown route" });
      return;
    }
    const photo = latestPhoto;
    if (!photo) {
      send(response, 404, { error: "Capture a photo on the board first" });
      return;
    }
    response.writeHead(200, {
      "Content-Type": photoType,
      "Content-Length": photo.data.length,
      "Cache-Control": "no-store",
      "X-Tuli-Received-At": photo.receivedAt,
      "X-Tuli-Context": photo.context,
      "Access-Control-Expose-Headers": "X-Tuli-Received-At, X-Tuli-Context",
      "X-Content-Type-Options": "nosniff",
    });
    response.end(photo.data);
  }

  return { receive, read };
}
