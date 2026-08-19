from __future__ import annotations

from fastapi import FastAPI, HTTPException, Query
from pydantic import BaseModel, Field
from sqlalchemy.exc import IntegrityError

from .repository import FaceRepository


class PersonCreate(BaseModel):
    employee_code: str = Field(min_length=1, max_length=128)
    display_name: str = Field(min_length=1, max_length=256)


def create_app(repository: FaceRepository) -> FastAPI:
    app = FastAPI(title="Secure Face Access API", version="0.1.0")

    @app.get("/health")
    def health() -> dict[str, str]:
        return {"status": "ok"}

    @app.get("/v1/persons")
    def list_people() -> list[dict[str, object]]:
        return repository.list_people()

    @app.post("/v1/persons", status_code=201)
    def create_person(body: PersonCreate) -> dict[str, str]:
        try:
            person_id = repository.create_person(body.employee_code, body.display_name)
        except (ValueError, IntegrityError) as exc:
            raise HTTPException(status_code=409, detail=str(exc)) from exc
        return {"id": person_id}

    @app.get("/v1/events")
    def list_events(limit: int = Query(default=100, ge=1, le=1000)) -> list[dict[str, object]]:
        return repository.list_events(limit=limit)

    return app
