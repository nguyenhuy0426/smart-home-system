from __future__ import annotations

import os
from datetime import UTC, datetime

import numpy as np

from face_access.crypto import TemplateCipher
from face_access.database import Database
from face_access.repository import FaceRepository


def test_repository_stores_only_encrypted_template_and_loads_active_records(tmp_path) -> None:
    database = Database(f"sqlite:///{tmp_path / 'test.db'}")
    database.create_schema()
    repository = FaceRepository(database, TemplateCipher(os.urandom(32)))
    person_id = repository.create_person("EMP-001", "Alice")
    vector = np.array([1.0, 0.0, 0.0], dtype=np.float32)

    profile_id = repository.add_template(
        person_id=person_id,
        embedding=vector,
        model_name="sface",
        model_version="2021dec",
    )

    records = repository.list_active_templates(model_name="sface", model_version="2021dec")
    assert len(records) == 1
    assert records[0].person_id == person_id
    assert records[0].template_id == profile_id
    assert records[0].model_name == "sface"
    assert records[0].model_version == "2021dec"
    np.testing.assert_array_equal(records[0].embedding, vector)
    raw = repository.get_raw_template_row(profile_id)
    assert vector.tobytes() not in raw.ciphertext


def test_deactivated_person_and_revoked_template_are_not_loaded(tmp_path) -> None:
    database = Database(f"sqlite:///{tmp_path / 'test.db'}")
    database.create_schema()
    repository = FaceRepository(database, TemplateCipher(os.urandom(32)))
    person_id = repository.create_person("EMP-002", "Bob")
    profile_id = repository.add_template(
        person_id=person_id,
        embedding=np.array([0.0, 1.0], dtype=np.float32),
        model_name="sface",
        model_version="2021dec",
    )

    repository.revoke_template(profile_id)
    assert repository.list_active_templates(model_name="sface", model_version="2021dec") == []

    profile_id_2 = repository.add_template(
        person_id=person_id,
        embedding=np.array([0.0, 1.0], dtype=np.float32),
        model_name="sface",
        model_version="2021dec",
    )
    repository.deactivate_person(person_id)
    assert profile_id_2
    assert repository.list_active_templates(model_name="sface", model_version="2021dec") == []


def test_repository_filters_templates_by_exact_model_identity(tmp_path) -> None:
    database = Database(f"sqlite:///{tmp_path / 'test.db'}")
    database.create_schema()
    repository = FaceRepository(database, TemplateCipher(os.urandom(32)))
    person_id = repository.create_person("EMP-004", "Dana")
    current_id = repository.add_template(
        person_id=person_id,
        embedding=np.array([1.0, 0.0], dtype=np.float32),
        model_name="sface",
        model_version="2021dec",
    )
    repository.add_template(
        person_id=person_id,
        embedding=np.array([0.0, 1.0], dtype=np.float32),
        model_name="sface",
        model_version="legacy",
    )

    records = repository.list_active_templates(model_name="sface", model_version="2021dec")

    assert [record.template_id for record in records] == [current_id]


def test_repository_adds_enrollment_batch_atomically(tmp_path) -> None:
    database = Database(f"sqlite:///{tmp_path / 'test.db'}")
    database.create_schema()
    repository = FaceRepository(database, TemplateCipher(os.urandom(32)))
    person_id = repository.create_person("EMP-005", "Eve")

    profile_ids = repository.add_templates(
        person_id=person_id,
        embeddings=[
            np.array([1.0, 0.0], dtype=np.float32),
            np.array([0.9, 0.1], dtype=np.float32),
        ],
        model_name="sface",
        model_version="2021dec",
    )

    records = repository.list_active_templates(model_name="sface", model_version="2021dec")
    assert len(profile_ids) == 2
    assert {record.template_id for record in records} == set(profile_ids)


def test_repository_records_attendance_event(tmp_path) -> None:
    database = Database(f"sqlite:///{tmp_path / 'test.db'}")
    database.create_schema()
    repository = FaceRepository(database, TemplateCipher(os.urandom(32)))
    person_id = repository.create_person("EMP-003", "Carol")
    occurred_at = datetime(2026, 7, 30, 12, 0, tzinfo=UTC)

    event_id = repository.record_event(
        person_id=person_id,
        camera_id="laptop-webcam",
        event_type="entry",
        decision="matched_test",
        score=0.81,
        liveness="challenge_only",
        reason="temporal_consensus",
        occurred_at=occurred_at,
    )

    events = repository.list_events(limit=10)
    assert events[0]["id"] == event_id
    assert events[0]["person_id"] == person_id
    assert events[0]["decision"] == "matched_test"
