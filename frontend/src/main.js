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
// intersection. Wide enough to cover dense central blocks (e.g. Piata Unirii, whose
// nearest routable segment is ~48m away since the square itself is pedestrian-only),
// tight enough to reject a click that's actually inside a building or a courtyard.
const MAX_SNAP_DISTANCE_M = 60;

const VEHICLE_COLOR = "#2563eb";
const ON_TRIP_COLOR = "#eab308"; // vehicle carrying a passenger, en route to drop them off
const REQUEST_COLOR = "#f97316";
const ASSIGNED_COLOR = "#16a34a";
const DESTINATION_COLOR = "#ec4899";

// idle/assigned/boarding stay VEHICLE_COLOR; only on_trip (passenger aboard) turns yellow.
const VEHICLE_COLOR_EXPRESSION = [
  "case",
  ["==", ["get", "status"], "on_trip"],
  ON_TRIP_COLOR,
  VEHICLE_COLOR,
];

// True for a vehicle or request actively attached to a trip (not idle/pending/picked_up).
const ACTIVE_STATUS_EXPRESSION = [
  "any",
  ["==", ["get", "status"], "assigned"],
  ["==", ["get", "status"], "boarding"],
  ["==", ["get", "status"], "on_trip"],
];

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
      "circle-stroke-color": ["case", ACTIVE_STATUS_EXPRESSION, ASSIGNED_COLOR, "#ffffff"],
      "circle-stroke-width": ["case", ACTIVE_STATUS_EXPRESSION, 3, 1.5],
    },
  });
}

map.on("load", () => {
  map.addSource("routes", {
    type: "geojson",
    data: { type: "FeatureCollection", features: [] },
  });
  map.addLayer({
    id: "routes-line",
    type: "line",
    source: "routes",
    paint: {
      "line-color": ASSIGNED_COLOR,
      "line-width": 2,
      "line-dasharray": [2, 2],
    },
  });

  addPointLayer("vehicles", VEHICLE_COLOR_EXPRESSION);
  addPointLayer("requests", REQUEST_COLOR);

  map.addSource("destination", {
    type: "geojson",
    data: { type: "FeatureCollection", features: [] },
  });
  map.addLayer({
    id: "destination-circle",
    type: "circle",
    source: "destination",
    paint: {
      "circle-radius": CIRCLE_RADIUS,
      "circle-color": DESTINATION_COLOR,
      "circle-stroke-color": "#ffffff",
      "circle-stroke-width": 1.5,
    },
  });

  // flush any state that arrived over /ws before the style finished loading
  renderVehicles();
  renderRequests();
  renderRoutes();
  renderDestination();
});

const addVehicleBtn = document.getElementById("add-vehicle-btn");
const addRequestBtn = document.getElementById("add-request-btn");
const eraseVehicleBtn = document.getElementById("erase-vehicle-btn");
const bulkVehicleCount = document.getElementById("bulk-vehicle-count");
const bulkVehicleBtn = document.getElementById("bulk-vehicle-btn");
const bulkRequestCount = document.getElementById("bulk-request-count");
const bulkRequestBtn = document.getElementById("bulk-request-btn");
const clearMapBtn = document.getElementById("clear-map-btn");
const modeHint = document.getElementById("mode-hint");

// "vehicle" | "request" | "erase" | null — what the next map click does.
let activeMode = null;
let nextVehicleId = 1;
let nextRequestId = 1;

const MODE_HINTS = {
  vehicle: "Click the map to place a car",
  request: "Click the map to place a request",
  erase: "Click a car to erase it",
};

function setMode(mode) {
  activeMode = activeMode === mode ? null : mode;
  addVehicleBtn.classList.toggle("active", activeMode === "vehicle");
  addRequestBtn.classList.toggle("active", activeMode === "request");
  eraseVehicleBtn.classList.toggle("active", activeMode === "erase");
  map.getCanvas().style.cursor = activeMode ? "crosshair" : "";
  modeHint.textContent = activeMode ? MODE_HINTS[activeMode] : "";
}

addVehicleBtn.addEventListener("click", () => setMode("vehicle"));
addRequestBtn.addEventListener("click", () => setMode("request"));
eraseVehicleBtn.addEventListener("click", () => setMode("erase"));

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

// vehicle_id -> { restingLon, restingLat, hasEverMoved, status, requestId, legPath, ... } — see vehiclePosition().
const vehicleState = new Map();
// request_id -> { lat, lon, status }, pinned to the click point.
const requestState = new Map();

function haversineM([lon1, lat1], [lon2, lat2]) {
  const kEarthRadiusM = 6371000;
  const toRad = (deg) => (deg * Math.PI) / 180;
  const dLat = toRad(lat2 - lat1);
  const dLon = toRad(lon2 - lon1);
  const a =
    Math.sin(dLat / 2) ** 2 +
    Math.cos(toRad(lat1)) * Math.cos(toRad(lat2)) * Math.sin(dLon / 2) ** 2;
  return 2 * kEarthRadiusM * Math.asin(Math.sqrt(a));
}

function cumulativeLengths(path) {
  const cumulative = [0];
  for (let i = 1; i < path.length; i++) {
    cumulative.push(cumulative[i - 1] + haversineM(path[i - 1], path[i]));
  }
  return cumulative;
}

// Point along `path` at `fraction` (0..1) of its total arc length.
function pointAtFraction(path, cumulative, fraction) {
  const totalLength = cumulative[cumulative.length - 1];
  if (path.length < 2 || totalLength === 0) return path[path.length - 1];

  const targetDist = fraction * totalLength;
  let i = 1;
  while (i < cumulative.length - 1 && cumulative[i] < targetDist) i++;

  const segStart = cumulative[i - 1];
  const segEnd = cumulative[i];
  const t = segEnd > segStart ? (targetDist - segStart) / (segEnd - segStart) : 0;
  const [lon1, lat1] = path[i - 1];
  const [lon2, lat2] = path[i];
  return [lon1 + (lon2 - lon1) * t, lat1 + (lat2 - lat1) * t];
}

// Interpolated along the route while mid-leg (extrapolated past the last server update), else resting.
function vehiclePosition(vehicle) {
  if (vehicle.status !== "idle" && vehicle.legPath && vehicle.legPath.length >= 2) {
    const elapsedS = (performance.now() - vehicle.legReceivedAt) / 1000;
    const remainingS = Math.max(0, vehicle.legRemainingS - elapsedS);
    const fraction =
      vehicle.legTotalS > 0 ? Math.min(1, Math.max(0, 1 - remainingS / vehicle.legTotalS)) : 1;
    const [lon, lat] = pointAtFraction(vehicle.legPath, vehicle.legCumulative, fraction);
    return { lon, lat };
  }
  return { lon: vehicle.restingLon, lat: vehicle.restingLat };
}

function renderVehicles() {
  const source = map.getSource("vehicles");
  if (!source) return;
  const features = [...vehicleState.entries()].map(([id, vehicle]) => {
    const { lon, lat } = vehiclePosition(vehicle);
    return {
      type: "Feature",
      geometry: { type: "Point", coordinates: [lon, lat] },
      properties: { vehicle_id: id, status: vehicle.status },
    };
  });
  source.setData({ type: "FeatureCollection", features });
}

function renderRequests() {
  const source = map.getSource("requests");
  if (!source) return;
  // Once picked up, the passenger's in the car — the marker disappears.
  const features = [...requestState.entries()]
    .filter(([, request]) => request.status !== "picked_up")
    .map(([id, request]) => ({
      type: "Feature",
      geometry: { type: "Point", coordinates: [request.lon, request.lat] },
      properties: { request_id: id, status: request.status },
    }));
  source.setData({ type: "FeatureCollection", features });
}

// vehicle_id whose route line is shown, or null; clicking its car or request picks it.
let selectedVehicleId = null;

function vehicleServingRequest(requestId) {
  for (const [id, vehicle] of vehicleState.entries()) {
    if (vehicle.requestId === requestId) return id;
  }
  return null;
}

// Draws the selected vehicle's actual road route (not a straight line).
function renderRoutes() {
  const source = map.getSource("routes");
  if (!source) return;

  const features = [];
  const vehicle = selectedVehicleId != null ? vehicleState.get(selectedVehicleId) : null;
  if (vehicle && vehicle.status !== "idle" && vehicle.legPath && vehicle.legPath.length >= 2) {
    features.push({
      type: "Feature",
      geometry: { type: "LineString", coordinates: vehicle.legPath },
      properties: {},
    });
  }
  source.setData({ type: "FeatureCollection", features });
}

// Selected vehicle's destination as a pink dot while on_trip — just the last point of its own route.
function renderDestination() {
  const source = map.getSource("destination");
  if (!source) return;

  const features = [];
  const vehicle = selectedVehicleId != null ? vehicleState.get(selectedVehicleId) : null;
  if (vehicle && vehicle.status === "on_trip" && vehicle.legPath?.length) {
    const [lon, lat] = vehicle.legPath[vehicle.legPath.length - 1];
    features.push({
      type: "Feature",
      geometry: { type: "Point", coordinates: [lon, lat] },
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
    const hasEverMoved = Boolean(existing?.hasEverMoved) || vehicle.status !== "idle";

    // Keep the click pin until the vehicle's first move, then trust the server's position.
    const restingLon =
      vehicle.status === "idle" && !hasEverMoved && existing ? existing.restingLon : vehicle.lon;
    const restingLat =
      vehicle.status === "idle" && !hasEverMoved && existing ? existing.restingLat : vehicle.lat;

    const legPath = vehicle.leg_path?.length ? vehicle.leg_path : null;
    vehicleState.set(vehicle.vehicle_id, {
      restingLon,
      restingLat,
      hasEverMoved,
      status: vehicle.status,
      requestId: vehicle.request_id,
      legPath,
      legCumulative: legPath ? cumulativeLengths(legPath) : null,
      legTotalS: vehicle.eta_s ?? 0,
      legRemainingS: vehicle.remaining_s ?? 0,
      legReceivedAt: performance.now(),
    });
  }
  for (const id of vehicleState.keys()) {
    if (!seenVehicleIds.has(id)) vehicleState.delete(id);
  }
  for (const id of seenVehicleIds) {
    if (id >= nextVehicleId) nextVehicleId = id + 1;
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
  for (const id of seenRequestIds) {
    if (id >= nextRequestId) nextRequestId = id + 1;
  }

  renderRequests();
  renderRoutes();
  renderDestination();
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

// Redraws vehicles every frame so motion stays smooth between the backend's ~2s ticks.
function animate() {
  renderVehicles();
  requestAnimationFrame(animate);
}
requestAnimationFrame(animate);

map.on("click", async (event) => {
  if (!activeMode) {
    const hits = map.queryRenderedFeatures(event.point, {
      layers: ["vehicles-circle", "requests-circle"],
    });

    let clickedVehicleId = null;
    if (hits.length > 0) {
      const hit = hits[0];
      clickedVehicleId =
        hit.layer.id === "vehicles-circle"
          ? hit.properties.vehicle_id
          : vehicleServingRequest(hit.properties.request_id);
    }

    selectedVehicleId = clickedVehicleId != null && clickedVehicleId === selectedVehicleId
      ? null // clicking the same one again deselects
      : clickedVehicleId;
    renderRoutes();
    renderDestination();
    return;
  }

  if (activeMode === "erase") {
    const hits = map.queryRenderedFeatures(event.point, { layers: ["vehicles-circle"] });
    if (hits.length === 0) {
      modeHint.textContent = "No car there — click directly on a car to erase it";
      return;
    }

    const vehicleId = hits[0].properties.vehicle_id;
    try {
      await fetchJson(`/vehicle/${vehicleId}`, { method: "DELETE" });
      vehicleState.delete(vehicleId);
      if (selectedVehicleId === vehicleId) selectedVehicleId = null;
      renderVehicles();
      renderRoutes();
      renderDestination();
      modeHint.textContent = MODE_HINTS.erase;
    } catch (err) {
      modeHint.textContent = `Failed to erase car: ${err.message}`;
    }
    return;
  }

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
      vehicleState.set(vehicleId, {
        restingLon: lng,
        restingLat: lat,
        hasEverMoved: false,
        status: "idle",
        requestId: undefined,
        legPath: null,
        legCumulative: null,
        legTotalS: 0,
        legRemainingS: 0,
        legReceivedAt: performance.now(),
      });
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

function parseBulkCount(input) {
  const count = Math.floor(Number(input.value));
  if (!Number.isFinite(count) || count < 1) return 1;
  return Math.min(count, 1000);
}

async function addVehiclesBulk(count) {
  const ids = Array.from({ length: count }, () => nextVehicleId++);
  const results = await Promise.allSettled(
    ids.map(async (vehicleId) => {
      const node = await fetchJson("/random-node");
      await fetchJson("/vehicle", {
        method: "POST",
        body: { vehicle_id: vehicleId, node_id: node.node_id },
      });
      vehicleState.set(vehicleId, {
        restingLon: node.lon,
        restingLat: node.lat,
        hasEverMoved: false,
        status: "idle",
        requestId: undefined,
        legPath: null,
        legCumulative: null,
        legTotalS: 0,
        legRemainingS: 0,
        legReceivedAt: performance.now(),
      });
    })
  );
  renderVehicles();

  const failed = results.filter((r) => r.status === "rejected").length;
  modeHint.textContent =
    failed > 0 ? `Added ${count - failed} car(s), ${failed} failed` : `Added ${count} car(s)`;
}

async function addRequestsBulk(count) {
  const ids = Array.from({ length: count }, () => nextRequestId++);
  const results = await Promise.allSettled(
    ids.map(async (requestId) => {
      const node = await fetchJson("/random-node");
      await fetchJson("/request", {
        method: "POST",
        body: { request_id: requestId, node_id: node.node_id },
      });
      requestState.set(requestId, { lat: node.lat, lon: node.lon, status: "pending" });
    })
  );
  renderRequests();

  const failed = results.filter((r) => r.status === "rejected").length;
  modeHint.textContent =
    failed > 0 ? `Added ${count - failed} request(s), ${failed} failed` : `Added ${count} request(s)`;
}

bulkVehicleBtn.addEventListener("click", () => addVehiclesBulk(parseBulkCount(bulkVehicleCount)));
bulkRequestBtn.addEventListener("click", () => addRequestsBulk(parseBulkCount(bulkRequestCount)));

clearMapBtn.addEventListener("click", async () => {
  try {
    const result = await fetchJson("/clear", { method: "POST" });
    vehicleState.clear();
    requestState.clear();
    selectedVehicleId = null;
    nextVehicleId = 1;
    nextRequestId = 1;
    renderVehicles();
    renderRequests();
    renderRoutes();
    renderDestination();
    modeHint.textContent = `Cleared ${result.vehicles_removed} car(s) and ${result.requests_removed} request(s)`;
  } catch (err) {
    modeHint.textContent = `Failed to clear map: ${err.message}`;
  }
});
