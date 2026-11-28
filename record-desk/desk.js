const byId = (id) => document.getElementById(id);
const storageKey = "tuli-record-desk-v1";
const glucoseStorageKey = "tuli-record-desk-glucose-v1";
const workflows = {
  inspection: {
    title: "New finding",
    label: "Finding",
    log: "Inspection log",
    save: "Save finding",
    empty: "Capture a photo, then add the finding it supports.",
    placeholder: "Example: Box blocking access to handwashing sink",
    sources: ["Officer observation", "Shop representative"],
  },
  care: {
    title: "New medical report",
    label: "Observation",
    log: "Care handoff",
    save: "Save medical report",
    empty: "Send a wound photo from Mosaico or enter an observation to start a report.",
    placeholder: "Describe what you saw or what the patient reported.",
    sources: ["Patient report", "Nurse observation", "Clinician observation"],
  },
  field: {
    title: "New field report",
    label: "Observation",
    log: "Field response log",
    save: "Save field report",
    empty: "Record what you saw or what someone told you. You can link a Mosaico photo.",
    placeholder: "Example: A staff member asked for a follow-up at the check-in station",
    sources: ["Officer observation", "Witness report"],
  },
};

const form = byId("entry-form");
const note = byId("finding");
const followUp = byId("follow-up");
const source = byId("source");
const camera = byId("camera-dialog");
const video = byId("camera-video");
const capture = byId("capture-photo");
const compare = byId("compare-live");
const devicePhoto = byId("device-photo");
const officerNote = byId("officer-note");
const timeFormat = new Intl.DateTimeFormat(undefined, { hour: "2-digit", minute: "2-digit" });
const reportTime = new Intl.DateTimeFormat(undefined, { dateStyle: "medium", timeStyle: "short" });
const drafts = new Map();
let activeMode = "";
let records = [];
let storageReadable = true;
let draftPhoto = null;
let draftOrigin = null;
let stream = null;
let cameraRequest = 0;
let photoRequest = 0;
let view = "record";
let draftRevision = 0;
let lastWoundAt = Date.now();
let checkingForWound = false;
let pendingPhotoRequest = null;

try {
  records = JSON.parse(localStorage.getItem(storageKey) ?? "[]");
  if (!Array.isArray(records)) throw new Error("Invalid record storage");
} catch {
  records = [];
  storageReadable = false;
  showStatus("Saved records could not be read in this browser.");
}

function showStatus(message) {
  byId("status").textContent = message;
}

function timestamp(date) {
  return timeFormat.format(new Date(date));
}

function setPhoto(photo) {
  draftPhoto = photo;
  if (photo?.kind === "wound") lastWoundAt = Math.max(lastWoundAt, Date.parse(photo.at));
  byId("preview").hidden = !photo;
  if (photo) byId("draft-photo").src = photo.data;
  else byId("draft-photo").removeAttribute("src");
}

function stopCamera() {
  cameraRequest += 1;
  stream?.getTracks().forEach((track) => track.stop());
  stream = null;
  video.srcObject = null;
}

function resetDraft() {
  photoRequest += 1;
  draftRevision += 1;
  draftOrigin = null;
  note.value = "";
  followUp.value = "";
  byId("photo-file").value = "";
  setPhoto(null);
  showStatus("");
}

function makePhoto(image, width, height) {
  const canvas = document.createElement("canvas");
  const scale = Math.min(1, 1120 / Math.max(width, height));
  canvas.width = Math.max(1, Math.round(width * scale));
  canvas.height = Math.max(1, Math.round(height * scale));
  const context = canvas.getContext("2d");
  context.fillStyle = "#ffffff";
  context.fillRect(0, 0, canvas.width, canvas.height);
  context.drawImage(image, 0, 0, canvas.width, canvas.height);
  return { data: canvas.toDataURL("image/jpeg", 0.75), at: new Date().toISOString() };
}

async function startCamera() {
  stopCamera();
  const request = cameraRequest;
  byId("live-frame").hidden = false;
  compare.disabled = true;
  capture.disabled = true;
  byId("camera-status").textContent = "Opening camera…";
  try {
    const selected = await navigator.mediaDevices.getUserMedia({
      video: { width: { ideal: 1280 }, height: { ideal: 720 } },
      audio: false,
    });
    if (request !== cameraRequest || !camera.open) {
      selected.getTracks().forEach((track) => track.stop());
      return;
    }
    stream = selected;
    video.srcObject = selected;
    await video.play();
    if (request !== cameraRequest) return;
    byId("camera-status").textContent = "";
    capture.disabled = false;
    compare.hidden = true;
  } catch {
    if (request !== cameraRequest) return;
    stopCamera();
    byId("live-frame").hidden = true;
    byId("camera-status").textContent = "Camera unavailable. Check browser permissions or choose a photo.";
  } finally {
    compare.disabled = false;
  }
}

function showCamera(photo = null) {
  byId("camera-title").textContent = photo ? "Evidence photo" : "Frame the scene";
  byId("saved-frame").hidden = !photo;
  byId("live-frame").hidden = true;
  byId("camera-status").textContent = "";
  capture.hidden = Boolean(photo);
  compare.hidden = !photo;
  if (photo) {
    byId("saved-photo").src = photo.data;
    byId("photo-time").textContent = `${photo.source ?? "Saved"} photo · ${timestamp(photo.at)}`;
  }
  camera.showModal();
  if (!photo) startCamera();
}

function printReport(row) {
  document.body.classList.add("printing-report");
  row.classList.add("print-selected");
  window.addEventListener("afterprint", () => {
    document.body.classList.remove("printing-report");
    row.classList.remove("print-selected");
  }, { once: true });
  window.print();
}

function renderRecords() {
  const doctor = view === "doctor";
  const mode = activeMode;
  const list = byId("records");
  const visible = records.filter((record) => doctor ? record.mode === "care" || record.mode === "field" : record.mode === mode);
  byId("timeline-title").textContent = doctor ? "Care and field reports" : workflows[mode].log;
  byId("timeline-count").textContent = visible.length
    ? `${visible.length} ${visible.length === 1 ? "record" : "records"}`
    : "";
  list.replaceChildren();
  if (!visible.length) {
    const empty = document.createElement("p");
    empty.className = "empty-state";
    empty.textContent = doctor ? "Saved care and field reports appear here." : workflows[mode].empty;
    list.append(empty);
    return;
  }
  for (const record of visible) {
    const row = document.createElement("article");
    row.className = "record";
    const meta = document.createElement("div");
    meta.className = "record-meta";
    const time = document.createElement("time");
    time.dateTime = record.origin?.recordedAt ?? record.at;
    time.textContent = (doctor || record.mode === "care" || record.origin ? reportTime : timeFormat).format(new Date(time.dateTime));
    const sourceLabel = record.origin?.source && record.origin.source !== record.source
      ? `${record.source} · ${record.origin.source}`
      : record.source;
    meta.append(time, sourceLabel);
    const observation = document.createElement("p");
    observation.className = "record-note";
    observation.textContent = record.note;
    row.append(meta, observation);
    if (record.followUp) {
      const detail = document.createElement("p");
      detail.className = "record-note";
      const label = document.createElement("strong");
      label.textContent = "Follow-up  ";
      detail.append(label, record.followUp);
      row.append(detail);
    }
    if (record.photo) {
      const button = document.createElement("button");
      button.className = "evidence-button";
      button.type = "button";
      button.textContent = record.photo.source === "Mosaico" ? "Open Mosaico photo" : "Open evidence photo";
      button.addEventListener("click", () => showCamera(record.photo));
      row.append(button);
    }
    if (record.mode === "care") {
      const title = document.createElement("h1");
      title.className = "report-print-only";
      title.textContent = "Tuli medical report";
      row.prepend(title);
      if (record.photo) {
        const printPhoto = document.createElement("img");
        printPhoto.className = "record-photo report-print-only";
        printPhoto.src = record.photo.data;
        printPhoto.alt = "Photo attached to this report";
        row.append(printPhoto);
      }
      const printButton = document.createElement("button");
      printButton.type = "button";
      printButton.className = "print-report";
      printButton.textContent = "Print report";
      printButton.addEventListener("click", () => printReport(row));
      row.append(printButton);
    }
    list.append(row);
  }
}

function updateWorkspace() {
  if (activeMode) drafts.set(activeMode, {
    note: note.value,
    followUp: followUp.value,
    source: source.value,
    photo: draftPhoto,
    origin: draftOrigin,
  });
  activeMode = byId("workspace").value;
  resetDraft();
  const flow = workflows[activeMode];
  byId("entry-title").textContent = flow.title;
  byId("finding-label").textContent = flow.label;
  byId("save-entry").textContent = flow.save;
  note.placeholder = flow.placeholder;
  source.replaceChildren(...flow.sources.map((entry) => new Option(entry, entry)));
  byId("follow-up-field").hidden = activeMode !== "care";
  byId("officer-note-tools").hidden = activeMode !== "field";
  const draft = drafts.get(activeMode);
  if (draft) {
    note.value = draft.note;
    followUp.value = draft.followUp;
    source.value = draft.source;
    setPhoto(draft.photo);
    draftOrigin = draft.origin;
  }
  renderRecords();
  void checkForWound();
}

function setView(next) {
  if (next !== view) {
    photoRequest += 1;
    draftRevision += 1;
  }
  view = next;
  const doctor = view === "doctor";
  byId("composer").hidden = view !== "record";
  byId("glucose-panel").hidden = !doctor;
  byId("workspace").hidden = doctor;
  byId("layout").classList.toggle("review", view === "review");
  byId("layout").classList.toggle("doctor", doctor);
  for (const name of ["record", "review", "doctor"]) byId(`${name}-view`).setAttribute("aria-pressed", view === name);
  renderRecords();
  if (doctor) renderGlucose();
  if (view === "record") void checkForWound();
  else byId("timeline-title").focus();
}

byId("workspace").addEventListener("change", updateWorkspace);
byId("record-view").addEventListener("click", () => setView("record"));
byId("review-view").addEventListener("click", () => setView("review"));
byId("doctor-view").addEventListener("click", () => setView("doctor"));
byId("open-camera").addEventListener("click", () => showCamera());
byId("close-camera").addEventListener("click", () => camera.close());
compare.addEventListener("click", startCamera);
camera.addEventListener("close", stopCamera);
window.addEventListener("pagehide", stopCamera);

capture.addEventListener("click", () => {
  if (!video.videoWidth || !video.videoHeight) return;
  photoRequest += 1;
  setPhoto(makePhoto(video, video.videoWidth, video.videoHeight));
  camera.close();
  showStatus("Photo attached to this draft.");
});

byId("remove-photo").addEventListener("click", () => {
  photoRequest += 1;
  setPhoto(null);
  showStatus("Photo removed from the draft.");
});

byId("upload-photo").addEventListener("click", () => byId("photo-file").click());

async function loadDevicePhoto(newerThan = null) {
  const response = await fetch("http://127.0.0.1:8766/device-photo", {
    cache: "no-store",
    signal: AbortSignal.timeout(4000),
  });
  if (response.status === 404) return null;
  if (!response.ok) throw new Error("Photo unavailable");
  const at = response.headers.get("X-Tuli-Received-At");
  const received = Date.parse(at);
  if (!Number.isFinite(received)) throw new Error("Invalid photo time");
  const kind = response.headers.get("X-Tuli-Context") === "wound" ? "wound" : "general";
  if (newerThan !== null && (kind !== "wound" || received <= newerThan)) {
    await response.body?.cancel();
    return null;
  }
  const blob = await response.blob();
  const image = await createImageBitmap(blob);
  image.close();
  const data = await new Promise((resolve, reject) => {
    const reader = new FileReader();
    reader.onload = () => resolve(reader.result);
    reader.onerror = reject;
    reader.readAsDataURL(blob);
  });
  return { data, at, source: "Mosaico", kind };
}

function canStartWoundDraft() {
  return activeMode === "care" && view === "record" && !document.hidden && !camera.open &&
    pendingPhotoRequest !== photoRequest && !note.value && !followUp.value && !draftPhoto;
}

async function checkForWound() {
  if (checkingForWound || !canStartWoundDraft()) return;
  checkingForWound = true;
  const request = photoRequest;
  try {
    const photo = await loadDevicePhoto(lastWoundAt);
    if (photo && request === photoRequest && canStartWoundDraft() && Date.parse(photo.at) > lastWoundAt) {
      setPhoto(photo);
      showStatus("Wound photo attached to a new draft. Enter your observation, then save the report.");
    }
  } catch {
    // Manual import still reports service errors on demand.
  } finally {
    checkingForWound = false;
  }
}

devicePhoto.addEventListener("click", async () => {
  if (draftPhoto) {
    showStatus("Remove the current draft photo before choosing a different one.");
    return;
  }
  const request = ++photoRequest;
  pendingPhotoRequest = request;
  devicePhoto.disabled = true;
  showStatus("Looking for the latest Mosaico photo…");
  try {
    const photo = await loadDevicePhoto();
    if (request !== photoRequest) return;
    if (!photo) {
      showStatus("Send a photo from Mosaico first.");
      return;
    }
    setPhoto(photo);
    const photoLabel = photo.kind === "wound" ? "Mosaico wound photo" : "Mosaico photo";
    showStatus(`${photoLabel} received at ${timestamp(photo.at)} and attached to this draft.`);
  } catch {
    if (request === photoRequest) showStatus("Mosaico photo unavailable. Check that Tuli's laptop service is running.");
  } finally {
    if (pendingPhotoRequest === request) pendingPhotoRequest = null;
    devicePhoto.disabled = false;
  }
});

officerNote.addEventListener("click", async () => {
  if (note.value.trim()) {
    showStatus("Save the current observation before importing another note.");
    return;
  }
  const revision = draftRevision;
  officerNote.disabled = true;
  try {
    const response = await fetch("http://127.0.0.1:8766/officer-note", {
      cache: "no-store",
      signal: AbortSignal.timeout(4000),
    });
    if (revision !== draftRevision || activeMode !== "field" || view !== "record") return;
    if (response.status === 404) {
      showStatus("No officer note has arrived from Mosaico.");
      return;
    }
    if (!response.ok) throw new Error("Officer note unavailable");
    const incoming = await response.json();
    if (revision !== draftRevision) return;
    if (note.value.trim()) {
      showStatus("Your current observation is still here. Save it before importing.");
      return;
    }
    const text = typeof incoming?.text === "string" ? incoming.text.trim() : "";
    const id = Number.isSafeInteger(incoming?.id) || typeof incoming?.id === "string" ? String(incoming.id).trim() : "";
    if (!id ||
        !text || text.length > note.maxLength || !Number.isFinite(Date.parse(incoming.recordedAt)) ||
        typeof incoming.source !== "string" || !incoming.source.trim()) {
      showStatus("The officer note is incomplete. Enter the observation here.");
      return;
    }
    if (records.some((record) => record.origin?.id === id)) {
      showStatus("This officer note is already saved.");
      return;
    }
    note.value = text;
    draftOrigin = { id, recordedAt: incoming.recordedAt, source: incoming.source.trim() };
    showStatus("Officer note added to the draft. Review it, then save the report.");
    note.focus();
  } catch {
    if (revision === draftRevision) showStatus("Officer note unavailable. You can enter the observation here.");
  } finally {
    officerNote.disabled = false;
  }
});

byId("photo-file").addEventListener("change", async (event) => {
  const file = event.target.files[0];
  event.target.value = "";
  if (!file) return;
  const request = ++photoRequest;
  pendingPhotoRequest = request;
  try {
    const image = await createImageBitmap(file);
    try {
      if (request !== photoRequest) return;
      setPhoto(makePhoto(image, image.width, image.height));
      showStatus("Photo attached to this draft.");
    } finally {
      image.close();
    }
  } catch {
    if (request === photoRequest) showStatus("Choose a readable image, such as a JPEG or PNG.");
  } finally {
    if (pendingPhotoRequest === request) pendingPhotoRequest = null;
  }
});

form.addEventListener("submit", (event) => {
  event.preventDefault();
  const text = note.value.trim();
  if (!text) {
    showStatus(activeMode === "care" ? "Enter a short observation before saving." : "Enter a short finding before saving.");
    note.focus();
    return;
  }
  if (!storageReadable) {
    showStatus("This browser could not read stored records. Your draft is still here.");
    return;
  }
  const record = {
    mode: byId("workspace").value,
    at: new Date().toISOString(),
    source: source.value,
    note: text,
    photo: draftPhoto,
  };
  if (activeMode === "care" && followUp.value.trim()) record.followUp = followUp.value.trim();
  if (activeMode === "field" && draftOrigin) record.origin = draftOrigin;
  const updated = [record, ...records];
  try {
    localStorage.setItem(storageKey, JSON.stringify(updated));
  } catch {
    showStatus("Browser storage is unavailable or full. Your draft is still here.");
    return;
  }
  records = updated;
  resetDraft();
  renderRecords();
  showStatus("Record saved.");
});

function readGlucose() {
  const saved = JSON.parse(localStorage.getItem(glucoseStorageKey) ?? "[]");
  if (!Array.isArray(saved)) throw new Error("Invalid glucose storage");
  return saved;
}

function renderGlucose() {
  const list = byId("glucose-readings");
  list.replaceChildren();
  let readings;
  try {
    readings = readGlucose();
  } catch {
    byId("glucose-status").textContent = "Saved readings could not be read in this browser.";
    return;
  }
  if (!readings.length) {
    const empty = document.createElement("p");
    empty.className = "empty-state";
    empty.textContent = "Entered readings appear here by case and unit, newest first.";
    list.append(empty);
    return;
  }
  const groups = new Map();
  for (const reading of readings.toSorted((a, b) => Date.parse(b.at) - Date.parse(a.at))) {
    const key = JSON.stringify([reading.caseLabel, reading.unit]);
    if (!groups.has(key)) {
      const group = document.createElement("section");
      group.className = "record";
      const label = document.createElement("h3");
      label.textContent = `${reading.caseLabel} · ${reading.unit}`;
      group.append(label);
      list.append(group);
      groups.set(key, group);
    }
    const entry = document.createElement("p");
    entry.className = "record-meta";
    const value = document.createElement("strong");
    value.textContent = `${reading.value} ${reading.unit}`;
    const at = document.createElement("time");
    at.dateTime = reading.at;
    at.textContent = reportTime.format(new Date(reading.at)) + " · Manual reading";
    entry.append(value, at);
    groups.get(key).append(entry);
  }
}

byId("glucose-form").addEventListener("submit", (event) => {
  event.preventDefault();
  const caseLabel = byId("glucose-case").value.trim();
  const input = byId("glucose-value");
  const timeInput = byId("glucose-time");
  const value = input.valueAsNumber;
  const unit = byId("glucose-unit").value;
  const status = byId("glucose-status");
  if (!caseLabel || !Number.isFinite(value) || value <= 0 || !["mg/dL", "mmol/L"].includes(unit)) {
    status.textContent = "Enter a case label, a positive reading, and its unit.";
    return;
  }
  const readingTime = timeInput.value ? new Date(timeInput.value) : new Date();
  if (!Number.isFinite(readingTime.getTime())) {
    status.textContent = "Choose a valid reading time.";
    return;
  }
  try {
    const reading = { caseLabel, value, unit, at: readingTime.toISOString() };
    localStorage.setItem(glucoseStorageKey, JSON.stringify([reading, ...readGlucose()]));
  } catch {
    status.textContent = "Could not save the reading. Your entry is still here.";
    return;
  }
  input.value = "";
  timeInput.value = "";
  renderGlucose();
  status.textContent = "Manual reading saved.";
});

updateWorkspace();
window.setInterval(checkForWound, 1500);
