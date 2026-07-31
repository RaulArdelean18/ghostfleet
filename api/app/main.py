from fastapi import FastAPI

app = FastAPI(title="ghostfleet-api")


@app.get("/health")
def health() -> dict:
    return {"status": "ok", "service": "api"}
