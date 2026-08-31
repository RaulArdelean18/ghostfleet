-- Ghostfleet MySQL schema, v1.

CREATE DATABASE IF NOT EXISTS ghostfleet
    CHARACTER SET utf8mb4
    COLLATE utf8mb4_unicode_ci;

USE ghostfleet;

-- Road graph nodes (intersections). `id` is the OpenStreetMap node id,
-- reused directly so graph data can be reloaded/joined against OSM
-- source extracts without a separate id-mapping table.
CREATE TABLE IF NOT EXISTS nodes (
    id  BIGINT UNSIGNED NOT NULL COMMENT 'OpenStreetMap node id',
    lat DOUBLE NOT NULL,
    lon DOUBLE NOT NULL,
    PRIMARY KEY (id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

-- Road graph edges. Directed: a bidirectional OSM way is loaded as two
-- rows (one per direction); a oneway street is loaded as one.
CREATE TABLE IF NOT EXISTS edges (
    id            BIGINT UNSIGNED NOT NULL AUTO_INCREMENT,
    from_node_id  BIGINT UNSIGNED NOT NULL,
    to_node_id    BIGINT UNSIGNED NOT NULL,
    length_m      DOUBLE NOT NULL,
    speed_kph     SMALLINT UNSIGNED NOT NULL,
    osm_way_id    BIGINT UNSIGNED NULL COMMENT 'source OSM way, for debugging',
    PRIMARY KEY (id),
    KEY idx_edges_from_node (from_node_id),
    KEY idx_edges_to_node (to_node_id),
    CONSTRAINT fk_edges_from_node FOREIGN KEY (from_node_id) REFERENCES nodes (id),
    CONSTRAINT fk_edges_to_node FOREIGN KEY (to_node_id) REFERENCES nodes (id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

-- Trip logs: one row per ride request, updated as it moves through its
-- lifecycle. `request_id`/`vehicle_id` are opaque ids minted by the live
-- system (API layer / dispatch engine), not foreign keys, since vehicles
-- and in-flight requests are live in-memory state, not persisted rows.
CREATE TABLE IF NOT EXISTS trips (
    id              BIGINT UNSIGNED NOT NULL AUTO_INCREMENT,
    request_id      VARCHAR(36) NOT NULL,
    vehicle_id      VARCHAR(36) NULL,
    origin_lat      DOUBLE NOT NULL,
    origin_lon      DOUBLE NOT NULL,
    destination_lat DOUBLE NOT NULL,
    destination_lon DOUBLE NOT NULL,
    status          ENUM('requested', 'assigned', 'picked_up', 'completed', 'cancelled')
                        NOT NULL DEFAULT 'requested',
    requested_at    DATETIME(3) NOT NULL,
    assigned_at     DATETIME(3) NULL,
    pickup_at       DATETIME(3) NULL,
    dropoff_at      DATETIME(3) NULL,
    distance_m      DOUBLE NULL,
    PRIMARY KEY (id),
    UNIQUE KEY uq_trips_request_id (request_id),
    KEY idx_trips_requested_at (requested_at),
    KEY idx_trips_status (status)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

-- Phase 6 demand-model POIs; fetched once by scripts/fetch_pois.py, separate from the routing extract.
CREATE TABLE IF NOT EXISTS poi_locations (
    id        BIGINT UNSIGNED NOT NULL AUTO_INCREMENT,
    osm_type  ENUM('node', 'way') NOT NULL COMMENT 'OSM node/way ids share no namespace',
    osm_id    BIGINT UNSIGNED NOT NULL,
    category  VARCHAR(32) NOT NULL COMMENT 'residential|campus|school|entertainment|shopping|office|transport_hub',
    subtype   VARCHAR(64) NULL COMMENT 'source OSM tag value, e.g. university',
    lat       DOUBLE NOT NULL,
    lon       DOUBLE NOT NULL,
    name      VARCHAR(255) NULL,
    hex_id    VARCHAR(16) NULL COMMENT 'H3 res-9 cell this POI falls in',
    PRIMARY KEY (id),
    UNIQUE KEY uq_poi_osm (osm_type, osm_id),
    KEY idx_poi_category (category),
    KEY idx_poi_hex (hex_id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;

-- POI counts per H3 res-9 hex + category; resolution must match the later trip aggregation.
CREATE TABLE IF NOT EXISTS poi_hex_scores (
    hex_id    VARCHAR(16) NOT NULL COMMENT 'H3 cell index, e.g. 891e2c4b1a3ffff',
    category  VARCHAR(32) NOT NULL,
    score     INT NOT NULL DEFAULT 0 COMMENT 'POIs of this category in the hex',
    PRIMARY KEY (hex_id, category)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4;
