# Database

MySQL schema for the road graph (nodes/edges) and trip logs.

Apply it with:

```
mysql -u root -p < schema.sql
```

The Python API layer (`api/app/trip_store.py`) writes to the `trips` table as
requests move through their lifecycle (requested/assigned/picked_up/completed).
It connects using these env vars, defaulting to a local root login:
`MYSQL_HOST` (127.0.0.1), `MYSQL_PORT` (3306), `MYSQL_USER` (root),
`MYSQL_PASSWORD` (empty), `MYSQL_DB` (ghostfleet). If MySQL isn't reachable at
startup, persistence is silently disabled and the live simulation keeps running.
