from __future__ import annotations

from collections.abc import Sequence
from datetime import UTC, datetime
from uuid import uuid4

import numpy as np
from sqlalchemy import select

from .crypto import EncryptedTemplate, TemplateCipher
from .database import AttendanceEventRow, BiometricProfileRow, Database, PersonRow
from .domain import TemplateRecord
from .matching import normalize_embedding


def _profile_aad(
    profile_id: str,
    person_id: str,
    model_name: str,
    model_version: str,
    dimension: int,
) -> bytes:
    return f"{profile_id}|{person_id}|{model_name}|{model_version}|{dimension}".encode("utf-8")


class FaceRepository:
    def __init__(self, database: Database, cipher: TemplateCipher) -> None:
        self._database = database
        self._cipher = cipher

    def create_person(self, employee_code: str, display_name: str) -> str:
        code = employee_code.strip()
        name = display_name.strip()
        if not code or not name:
            raise ValueError("employee_code and display_name are required")
        person_id = str(uuid4())
        with self._database.session() as session, session.begin():
            session.add(PersonRow(id=person_id, employee_code=code, display_name=name, active=True))
        return person_id

    def list_people(self) -> list[dict[str, object]]:
        with self._database.session() as session:
            rows = session.scalars(select(PersonRow).order_by(PersonRow.employee_code)).all()
            return [
                {
                    "id": row.id,
                    "employee_code": row.employee_code,
                    "display_name": row.display_name,
                    "active": row.active,
                    "created_at": row.created_at,
                }
                for row in rows
            ]

    def deactivate_person(self, person_id: str) -> None:
        with self._database.session() as session, session.begin():
            row = session.get(PersonRow, person_id)
            if row is None:
                raise KeyError(f"person not found: {person_id}")
            row.active = False

    def add_template(
        self,
        *,
        person_id: str,
        embedding: np.ndarray,
        model_name: str,
        model_version: str,
    ) -> str:
        return self.add_templates(
            person_id=person_id,
            embeddings=[embedding],
            model_name=model_name,
            model_version=model_version,
        )[0]

    def add_templates(
        self,
        *,
        person_id: str,
        embeddings: Sequence[np.ndarray],
        model_name: str,
        model_version: str,
    ) -> list[str]:
        if not embeddings:
            raise ValueError("at least one embedding is required")
        rows: list[BiometricProfileRow] = []
        profile_ids: list[str] = []
        for embedding in embeddings:
            vector = normalize_embedding(embedding)
            profile_id = str(uuid4())
            aad = _profile_aad(profile_id, person_id, model_name, model_version, int(vector.size))
            encrypted = self._cipher.encrypt(vector, aad=aad)
            profile_ids.append(profile_id)
            rows.append(
                BiometricProfileRow(
                    id=profile_id,
                    person_id=person_id,
                    model_name=model_name,
                    model_version=model_version,
                    dimension=encrypted.dimension,
                    ciphertext=encrypted.ciphertext,
                    template_nonce=encrypted.template_nonce,
                    wrapped_dek=encrypted.wrapped_dek,
                    wrap_nonce=encrypted.wrap_nonce,
                )
            )
        with self._database.session() as session, session.begin():
            person = session.get(PersonRow, person_id)
            if person is None:
                raise KeyError(f"person not found: {person_id}")
            if not person.active:
                raise ValueError("cannot enroll a deactivated person")
            session.add_all(rows)
        return profile_ids

    def revoke_template(self, profile_id: str) -> None:
        with self._database.session() as session, session.begin():
            row = session.get(BiometricProfileRow, profile_id)
            if row is None:
                raise KeyError(f"template not found: {profile_id}")
            row.revoked_at = datetime.now(UTC)

    def list_active_templates(self, *, model_name: str, model_version: str) -> list[TemplateRecord]:
        with self._database.session() as session:
            statement = (
                select(BiometricProfileRow, PersonRow)
                .join(PersonRow, BiometricProfileRow.person_id == PersonRow.id)
                .where(
                    BiometricProfileRow.revoked_at.is_(None),
                    PersonRow.active.is_(True),
                    BiometricProfileRow.model_name == model_name,
                    BiometricProfileRow.model_version == model_version,
                )
            )
            output: list[TemplateRecord] = []
            for profile, person in session.execute(statement).all():
                encrypted = EncryptedTemplate(
                    ciphertext=profile.ciphertext,
                    template_nonce=profile.template_nonce,
                    wrapped_dek=profile.wrapped_dek,
                    wrap_nonce=profile.wrap_nonce,
                    dimension=profile.dimension,
                )
                aad = _profile_aad(
                    profile.id,
                    profile.person_id,
                    profile.model_name,
                    profile.model_version,
                    profile.dimension,
                )
                embedding = self._cipher.decrypt(encrypted, aad=aad)
                output.append(
                    TemplateRecord(
                        person_id=person.id,
                        display_name=person.display_name,
                        template_id=profile.id,
                        embedding=embedding,
                        model_name=profile.model_name,
                        model_version=profile.model_version,
                    )
                )
            return output

    def get_raw_template_row(self, profile_id: str) -> BiometricProfileRow:
        with self._database.session() as session:
            row = session.get(BiometricProfileRow, profile_id)
            if row is None:
                raise KeyError(f"template not found: {profile_id}")
            session.expunge(row)
            return row

    def record_event(
        self,
        *,
        person_id: str | None,
        camera_id: str,
        event_type: str,
        decision: str,
        score: float,
        liveness: str,
        reason: str,
        occurred_at: datetime,
    ) -> str:
        event_id = str(uuid4())
        with self._database.session() as session, session.begin():
            if person_id is not None and session.get(PersonRow, person_id) is None:
                raise KeyError(f"person not found: {person_id}")
            session.add(
                AttendanceEventRow(
                    id=event_id,
                    person_id=person_id,
                    camera_id=camera_id,
                    event_type=event_type,
                    decision=decision,
                    score=float(score),
                    liveness=liveness,
                    reason=reason,
                    occurred_at=occurred_at,
                )
            )
        return event_id

    def list_events(self, *, limit: int = 100) -> list[dict[str, object]]:
        if limit <= 0 or limit > 1000:
            raise ValueError("limit must be in [1, 1000]")
        with self._database.session() as session:
            rows = session.scalars(
                select(AttendanceEventRow)
                .order_by(AttendanceEventRow.occurred_at.desc())
                .limit(limit)
            ).all()
            return [
                {
                    "id": row.id,
                    "person_id": row.person_id,
                    "camera_id": row.camera_id,
                    "event_type": row.event_type,
                    "decision": row.decision,
                    "score": row.score,
                    "liveness": row.liveness,
                    "reason": row.reason,
                    "occurred_at": row.occurred_at,
                }
                for row in rows
            ]
