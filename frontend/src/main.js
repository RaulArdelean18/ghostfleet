import maplibregl from "maplibre-gl";
import "maplibre-gl/dist/maplibre-gl.css";

const CLUJ_NAPOCA_CENTER = [23.5899542, 46.769379];

// Cluj-Napoca municipality bounding box
const CLUJ_NAPOCA_BOUNDS = [
  [23.45, 46.70], // southwest
  [23.74, 46.85], // northeast
];

const API_BASE_URL = import.meta.env.VITE_API_BASE_URL ?? "http://localhost:8000";

// distance_m from the API is measured to the nearest road segment, not the nearest
// intersection, so this is close to literal street width + a small margin — enough
// to allow a slightly imprecise click on the road, tight enough to reject a click
// that's actually inside a building or a courtyard.
const MAX_SNAP_DISTANCE_M = 25;

const VEHICLE_COLOR = "#2563eb";
const REQUEST_COLOR = "#f97316";
const ASSIGNED_COLOR = "#16a34a";

// Circle layers (not DOM markers) so points actually scale with zoom instead of
// staying a fixed pixel size regardless of how far out the map is.
const CIRCLE_RADIUS = ["interpolate", ["linear"], ["zoom"], 12, 3, 16, 9];

const map = new maplibregl.Map({
  container: "map",
  style: "https://tiles.openfreemap.org/styles/liberty",
  center: CLUJ_NAPOCA_CENTER,
  zoom: 13,
  minZoom: 12,
  maxBounds: CLUJ_NAPOCA_BOUNDS,
});

map.addControl(new maplibregl.NavigationControl(), "top-right");

function addPointLayer(id, color) {
  map.addSource(id, { type: "geojson", data: { type: "FeatureCollection", features: [] } });
  map.addLayer({
    id: `${id}-circle`,
    type: "circle",
    source: id,
    paint: {
      "circle-radius": CIRCLE_RADIUS,
      "circle-color": color,
      "circle-stroke-color": ["case", ["==", ["get", "status"], "assigned"], ASSIGNED_COLOR, "#ffffff"],
      "circle-stroke-width": ["case", ["==", ["get", "status"], "assigned"], 3, 1.5],
    },
  });
}

map.on("load", () => {
  map.addSource("assignments", {
    type: "geojson",
    data: { type: "FeatureCollection", features: [] },
  });
  map.addLayer({
    id: "assignments-line",
    type: "line",
    source: "assignments",
    paint: {
      "line-color": ASSIGNED_COLOR,
      "line-width": 2,
      "line-dasharray": [2, 2],
    },
  });

  addPointLayer("vehicles", VEHICLE_COLOR);
  addPointLayer("requests", REQUEST_COLOR);

  // flush any state that arrived over /ws before the style finished loading
  renderVehicles();
  renderRequests();
  updateAssignmentLines();
});

const addVehicleBtn = document.getElementById("add-vehicle-btn");
const addRequestBtn = document.getElementById("add-request-btn");
const modeHint = document.getElementById("mode-hint");

// "vehicle" | "request" | null — which entity the next map click will place.
let activeMode = null;
let nextVehicleId = 1;
let nextRequestId = 1;

function setMode(mode) {
  activeMode = activeMode === mode ? null : mode;
  addVehicleBtn.classList.toggle("active", activeMode === "vehicle");
  addRequestBtn.classList.toggle("active", activeMode === "request");
  map.getCanvas().style.cursor = activeMode ? "crosshair" : "";
  modeHint.textContent = activeMode
    ? `Click the map to place a ${activeMode === "vehicle" ? "car" : "request"}`
    : "";
}

addVehicleBtn.addEventListener("click", () => setMode("vehicle"));
addRequestBtn.addEventListener("click", () => setMode("request"));

async function fetchJson(path, { method = "GET", body } = {}) {
  const response = await fetch(`${API_BASE_URL}${path}`, {
    method,
    headers: body ? { "Content-Type": "application/json" } : undefined,
    body: body ? JSON.stringify(body) : undefined,
  });
  if (!response.ok) {
    const detail = await response.json().catch(() => ({}));
    throw new Error(detail.detail ?? `HTTP ${response.status}`);
  }
  return response.json();
}

// vehicle_id / request_id -> { lat, lon, status, requestId? }. lat/lon here is the
// *display* position: for entities this client placed, it's pinned to the exact
// click point and never overwritten by the road-snapped node position the server
// tracks internally (that snap is only ever a few meters, but visibly not the same
// spot the user clicked) — so a click always shows the dot exactly where it landed.
const vehicleState = new Map();
const requestState = new Map();

function toFeatureCollection(stateMap, idKey) {
  return {
    type: "FeatureCollection",
    features: [...stateMap.entries()].map(([id, entry]) => ({
      type: "Feature",
      geometry: { type: "Point", coordinates: [entry.lon, entry.lat] },
      properties: { [idKey]: id, status: entry.status },
    })),
  };
}

function renderVehicles() {
  const source = map.getSource("vehicles");
  if (source) source.setData(toFeatureCollection(vehicleState, "vehicle_id"));
}

function renderRequests() {
  const source = map.getSource("requests");
  if (source) source.setData(toFeatureCollection(requestState, "request_id"));
}

function updateAssignmentLines() {
  const source = map.getSource("assignments");
  if (!source) return; // map style hasn't finished loading yet

  const features = [];
  for (const vehicle of vehicleState.values()) {
    if (vehicle.status !== "assigned") continue;
    const request = requestState.get(vehicle.requestId);
    if (!request) continue;
    features.push({
      type: "Feature",
      geometry: {
        type: "LineString",
        coordinates: [
          [vehicle.lon, vehicle.lat],
          [request.lon, request.lat],
        ],
      },
      properties: {},
    });
  }
  source.setData({ type: "FeatureCollection", features });
}

function applyState(state) {
  const seenVehicleIds = new Set();
  for (const vehicle of state.vehicles ?? []) {
    seenVehicleIds.add(vehicle.vehicle_id);
    const existing = vehicleState.get(vehicle.vehicle_id);
    vehicleState.set(vehicle.vehicle_id, {
      lat: existing ? existing.lat : vehicle.lat,
      lon: existing ? existing.lon : vehicle.lon,
      status: vehicle.status,
      requestId: vehicle.request_id,
    });
  }
  for (const id of vehicleState.keys()) {
    if (!seenVehicleIds.has(id)) vehicleState.delete(id);
  }

  const seenRequestIds = new Set();
  for (const request of state.requests ?? []) {
    seenRequestIds.add(request.request_id);
    const existing = requestState.get(request.request_id);
    requestState.set(request.request_id, {
      lat: existing ? existing.lat : request.lat,
      lon: existing ? existing.lon : request.lon,
      status: request.status,
    });
  }
  for (const id of requestState.keys()) {
    if (!seenRequestIds.has(id)) requestState.delete(id);
  }

  renderVehicles();
  renderRequests();
  updateAssignmentLines();
}

function connectStateSocket() {
  const socket = new WebSocket(`${API_BASE_URL.replace(/^http/, "ws")}/ws`);
  socket.addEventListener("message", (event) => {
    try {
      applyState(JSON.parse(event.data));
    } catch (err) {
      console.error("failed to parse /ws state message", err);
    }
  });
  socket.addEventListener("close", () => setTimeout(connectStateSocket, 1000));
  socket.addEventListener("error", () => socket.close());
}

connectStateSocket();

map.on("click", async (event) => {
  if (!activeMode) return;
  const mode = activeMode;
  const { lat, lng } = event.lngLat;

  try {
    const nearest = await fetchJson(`/nearest-node?lat=${lat}&lon=${lng}`);

    if (nearest.distance_m > MAX_SNAP_DISTANCE_M) {
      const noun = mode === "vehicle" ? "a car" : "a request";
      modeHint.textContent = `Can't place ${noun} there — no street nearby, click on a road`;
      return;
    }

    if (mode === "vehicle") {
      const vehicleId = nextVehicleId++;
      await fetchJson("/vehicle", {
        method: "POST",
        body: { vehicle_id: vehicleId, node_id: nearest.node_id },
      });
      vehicleState.set(vehicleId, { lat, lon: lng, status: "idle" });
      renderVehicles();
    } else {
      const requestId = nextRequestId++;
      await fetchJson("/request", {
        method: "POST",
        body: { request_id: requestId, node_id: nearest.node_id },
      });
      requestState.set(requestId, { lat, lon: lng, status: "pending" });
      renderRequests();
    }

    modeHint.textContent = `Click the map to place a ${mode === "vehicle" ? "car" : "request"}`;
  } catch (err) {
    modeHint.textContent = `Failed to add ${mode}: ${err.message}`;
  }
});
