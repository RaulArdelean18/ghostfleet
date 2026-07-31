import maplibregl from "maplibre-gl";
import "maplibre-gl/dist/maplibre-gl.css";

const CLUJ_NAPOCA_CENTER = [23.5899542, 46.769379];

// Cluj-Napoca municipality bounding box
const CLUJ_NAPOCA_BOUNDS = [
  [23.45, 46.70], // southwest
  [23.74, 46.85], // northeast
];

const map = new maplibregl.Map({
  container: "map",
  style: "https://tiles.openfreemap.org/styles/liberty",
  center: CLUJ_NAPOCA_CENTER,
  zoom: 13,
  maxBounds: CLUJ_NAPOCA_BOUNDS,
});

map.addControl(new maplibregl.NavigationControl(), "top-right");
