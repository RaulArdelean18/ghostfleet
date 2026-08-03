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

const map = new maplibregl.Map({
  container: "map",
  style: "https://tiles.openfreemap.org/styles/liberty",
  center: CLUJ_NAPOCA_CENTER,
  zoom: 13,
  maxBounds: CLUJ_NAPOCA_BOUNDS,
});

map.addControl(new maplibregl.NavigationControl(), "top-right");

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

function addMarker(lat, lon, kind) {
  const el = document.createElement("div");
  el.className = `marker marker-${kind}`;
  new maplibregl.Marker({ element: el }).setLngLat([lon, lat]).addTo(map);
}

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
      await fetchJson("/vehicle", {
        method: "POST",
        body: { vehicle_id: nextVehicleId++, node_id: nearest.node_id },
      });
    } else {
      await fetchJson("/request", {
        method: "POST",
        body: { request_id: nextRequestId++, node_id: nearest.node_id },
      });
    }

    addMarker(lat, lng, mode);
    modeHint.textContent = `Click the map to place a ${mode === "vehicle" ? "car" : "request"}`;
  } catch (err) {
    modeHint.textContent = `Failed to add ${mode}: ${err.message}`;
  }
});
