from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path

import cv2
import uvicorn
from uniface import set_cache_dir

from .api import create_app
from .calibration import (
    calibrate_identity_scores,
    file_sha256,
    read_identity_scores,
    write_calibration_artifact,
)
from .camera import OpenCvFrameSource
from .config import AppConfig, MIN_COSINE_THRESHOLD, load_config
from .crypto import generate_master_key_file
from .enrollment import (
    EnrollmentSample,
    check_enrollment_identity,
    validate_enrollment_samples,
)
from .integrity import ChecksumError, require_pinned_files
from .passive_liveness import (
    PassiveLivenessDetector,
    SPOOF_V1SE_MODEL_FILENAME,
    SPOOF_V2_MODEL_FILENAME,
)
from .pipeline import RecognitionPipeline, draw_decisions
from .quality import QualityGate
from .runtime import build_database, build_repository
from .uniface_recognition import UniFaceRecognizer
from .uniface_vision import (
    DETECTION_MODEL_FILENAME,
    HEADPOSE_MODEL_FILENAME,
    UniFaceDetector,
    validate_uniface_assets,
)

_UNIFACE_CACHE_FILENAMES = (
    DETECTION_MODEL_FILENAME,
    HEADPOSE_MODEL_FILENAME,
    SPOOF_V1SE_MODEL_FILENAME,
    SPOOF_V2_MODEL_FILENAME,
)


def _config(path: str) -> AppConfig:
    return load_config(Path(path))


def _pinned_model_files(config: AppConfig) -> list[Path]:
    cache_dir = config.uniface.cache_dir
    return [
        config.recognition.model_path,
        *(cache_dir / name for name in _UNIFACE_CACHE_FILENAMES),
    ]


def verify_model_integrity(config: AppConfig) -> None:
    """Check every weight against its pinned digest before it is loaded into a runtime."""
    if config.security.model_checksum_file is None:
        raise ChecksumError("security.model_checksum_file is not configured")
    require_pinned_files(
        _pinned_model_files(config),
        manifest_path=config.security.model_checksum_file,
        root=config.project_root,
    )


def _models(config: AppConfig) -> tuple[UniFaceDetector, UniFaceRecognizer, PassiveLivenessDetector]:
    verify_model_integrity(config)
    set_cache_dir(str(config.uniface.cache_dir))
    analyzer = UniFaceDetector()
    recognizer = UniFaceRecognizer()
    pad_detector = PassiveLivenessDetector(real_threshold=config.uniface.pad_real_threshold)
    return analyzer, recognizer, pad_detector


def _quality_gate(config: AppConfig) -> QualityGate:
    rc = config.recognition
    return QualityGate(
        min_face_size=rc.min_face_size,
        max_abs_yaw=rc.max_abs_yaw,
        max_abs_pitch=rc.max_abs_pitch,
        max_abs_roll=rc.max_abs_roll,
        blur_variance_threshold=rc.blur_variance_threshold,
        min_face_brightness=rc.min_face_brightness,
        max_face_brightness=rc.max_face_brightness,
        min_face_contrast=rc.min_face_contrast,
    )


def cmd_init_key(args: argparse.Namespace) -> int:
    generate_master_key_file(Path(args.path), overwrite=args.overwrite)
    print(f"created master key: {Path(args.path).expanduser().resolve()}")
    return 0


def cmd_init_db(args: argparse.Namespace) -> int:
    config = _config(args.config)
    build_database(config)
    print("database schema ready")
    return 0


def cmd_add_person(args: argparse.Namespace) -> int:
    repository = build_repository(_config(args.config))
    person_id = repository.create_person(args.employee_code, args.display_name)
    print(person_id)
    return 0


def cmd_list_people(args: argparse.Namespace) -> int:
    for row in build_repository(_config(args.config)).list_people():
        print(f"{row['id']}\t{row['employee_code']}\t{row['display_name']}\tactive={row['active']}")
    return 0


def cmd_validate_assets(args: argparse.Namespace) -> int:
    config = _config(args.config)
    missing = validate_uniface_assets(config.uniface.cache_dir, _UNIFACE_CACHE_FILENAMES)
    if not config.recognition.model_path.is_file():
        missing.append(str(config.recognition.model_path))
    if missing:
        print("missing assets:", file=sys.stderr)
        for path in missing:
            print(f"- {path}", file=sys.stderr)
        return 2
    try:
        verify_model_integrity(config)
    except ChecksumError as error:
        print(f"model integrity check failed: {error}", file=sys.stderr)
        return 2
    print("all required model assets are present and match their pinned digests")
    return 0


def cmd_calibrate_scores(args: argparse.Namespace) -> int:
    config = _config(args.config)
    scores_path = Path(args.scores).expanduser().resolve()
    output_path = Path(args.output).expanduser().resolve()
    if output_path.exists() and not args.overwrite:
        raise FileExistsError(f"calibration artifact already exists: {output_path}")
    verify_model_integrity(config)
    artifact = calibrate_identity_scores(
        read_identity_scores(scores_path),
        model_name=config.recognition.model_name,
        model_version=config.recognition.model_version,
        model_sha256=file_sha256(config.recognition.model_path),
        target_fpir=args.target_fpir,
        minimum_threshold=MIN_COSINE_THRESHOLD,
    )
    write_calibration_artifact(output_path, artifact)
    print(
        f"calibration_id={artifact.calibration_id} "
        f"cosine_threshold={artifact.cosine_threshold:.12g} "
        f"second_best_margin={artifact.second_best_margin:.12g} "
        f"observed_fpir={artifact.observed_fpir:.6g} "
        f"observed_fnir={artifact.observed_fnir:.6g} "
        f"artifact_sha256={file_sha256(output_path)}"
    )
    return 0


def cmd_enroll(args: argparse.Namespace) -> int:
    config = _config(args.config)
    repository = build_repository(config)
    if args.interval <= 0.0:
        raise ValueError("enrollment interval must be positive")
    people = {str(row["id"]): row for row in repository.list_people()}
    person = people.get(args.person_id)
    if person is None:
        raise KeyError(f"person not found: {args.person_id}")
    if not bool(person["active"]):
        raise ValueError("cannot enroll a deactivated person")
    existing_templates = repository.list_active_templates(
        model_name=config.recognition.model_name,
        model_version=config.recognition.model_version,
    )
    if existing_templates and not config.recognition.threshold_calibrated:
        print(
            "warning: duplicate screening uses an uncalibrated threshold; "
            "door authorization remains disabled",
            file=sys.stderr,
        )
    analyzer, recognizer, _pad_detector = _models(config)
    quality_gate = _quality_gate(config)
    collected: list[EnrollmentSample] = []
    last_capture = 0.0
    try:
        with OpenCvFrameSource(
            config.camera.source,
            width=config.camera.width,
            height=config.camera.height,
            reconnect_delay_seconds=config.camera.reconnect_delay_seconds,
        ) as source:
            for captured in source.frames():
                frame = captured.image
                status = "show exactly one face; include frontal, left, and right poses"
                geometries = analyzer.analyze(frame)
                if len(geometries) == 1:
                    geometry = geometries[0]
                    quality = quality_gate.evaluate(frame, geometry)
                    status = quality.reason
                    now = time.monotonic()
                    if quality.passed and now - last_capture >= args.interval:
                        try:
                            embedding = recognizer.extract(
                                frame, geometry.box, geometry.landmarks
                            )
                        except (ValueError, RuntimeError, cv2.error) as exc:
                            status = f"embedding_failed:{type(exc).__name__}"
                        else:
                            collected.append(
                                EnrollmentSample(
                                    embedding=embedding,
                                    yaw_deg=geometry.yaw_deg,
                                )
                            )
                            last_capture = now
                            status = f"captured {len(collected)}/{args.samples}"
                elif len(geometries) > 1:
                    status = "multiple faces detected"
                cv2.putText(
                    frame,
                    status,
                    (20, 30),
                    cv2.FONT_HERSHEY_SIMPLEX,
                    0.7,
                    (255, 255, 255),
                    2,
                )
                cv2.imshow("Enrollment - q to cancel", frame)
                if len(collected) >= args.samples:
                    break
                if cv2.waitKey(1) & 0xFF == ord("q"):
                    print("enrollment cancelled; no templates stored", file=sys.stderr)
                    return 1
    finally:
        cv2.destroyAllWindows()
    embeddings = validate_enrollment_samples(
        collected,
        consistency_threshold=config.recognition.cosine_threshold,
        center_abs_yaw=config.recognition.enrollment_center_abs_yaw,
        side_yaw=config.recognition.enrollment_side_yaw,
        minimum_yaw_span=config.recognition.enrollment_min_yaw_span,
    )
    identity = check_enrollment_identity(
        embeddings,
        existing_templates,
        target_person_id=args.person_id,
        threshold=config.recognition.cosine_threshold,
        second_best_margin=config.recognition.second_best_margin,
    )
    if not identity.accepted:
        print(
            f"enrollment rejected: {identity.reason}; "
            f"matched_person_id={identity.matched_person_id}; score={identity.score:.6f}",
            file=sys.stderr,
        )
        return 2
    repository.add_templates(
        person_id=args.person_id,
        embeddings=embeddings,
        model_name=config.recognition.model_name,
        model_version=config.recognition.model_version,
    )
    print(f"stored {len(embeddings)} encrypted templates for {args.person_id}")
    return 0


def cmd_run(args: argparse.Namespace) -> int:
    config = _config(args.config)
    repository = build_repository(config)
    analyzer, recognizer, pad_detector = _models(config)
    pipeline = RecognitionPipeline(
        config=config,
        repository=repository,
        analyzer=analyzer,
        recognizer=recognizer,
        pad_detector=pad_detector,
    )
    pipeline.refresh_templates(force=True)
    with OpenCvFrameSource(
        config.camera.source,
        width=config.camera.width,
        height=config.camera.height,
        reconnect_delay_seconds=config.camera.reconnect_delay_seconds,
    ) as source:
        for captured in source.frames():
            decisions = pipeline.process(captured.image)
            if args.preview:
                preview = draw_decisions(captured.image, decisions)
                cv2.imshow("Secure Face Access - q to quit", preview)
                if cv2.waitKey(1) & 0xFF == ord("q"):
                    break
    cv2.destroyAllWindows()
    return 0


def cmd_serve(args: argparse.Namespace) -> int:
    repository = build_repository(_config(args.config))
    uvicorn.run(create_app(repository), host=args.host, port=args.port, log_level="info")
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="face-access")
    parser.add_argument("--config", default="config.yaml")
    sub = parser.add_subparsers(dest="command", required=True)

    init_key = sub.add_parser("init-key")
    init_key.add_argument("--path", default="secrets/master_key.b64")
    init_key.add_argument("--overwrite", action="store_true")
    init_key.set_defaults(func=cmd_init_key)

    init_db = sub.add_parser("init-db")
    init_db.set_defaults(func=cmd_init_db)

    add_person = sub.add_parser("add-person")
    add_person.add_argument("--employee-code", required=True)
    add_person.add_argument("--display-name", required=True)
    add_person.set_defaults(func=cmd_add_person)

    list_people = sub.add_parser("list-persons")
    list_people.set_defaults(func=cmd_list_people)

    validate = sub.add_parser("validate-assets")
    validate.set_defaults(func=cmd_validate_assets)

    calibrate = sub.add_parser("calibrate-scores")
    calibrate.add_argument("--scores", required=True)
    calibrate.add_argument("--output", required=True)
    calibrate.add_argument("--target-fpir", type=float, default=0.001)
    calibrate.add_argument("--overwrite", action="store_true")
    calibrate.set_defaults(func=cmd_calibrate_scores)


    enroll = sub.add_parser("enroll")
    enroll.add_argument("--person-id", required=True)
    enroll.add_argument("--samples", type=int, default=8, choices=range(3, 21), metavar="3..20")
    enroll.add_argument("--interval", type=float, default=0.5)
    enroll.set_defaults(func=cmd_enroll)

    run = sub.add_parser("run")
    run.add_argument("--preview", action="store_true")
    run.set_defaults(func=cmd_run)

    serve = sub.add_parser("serve")
    serve.add_argument("--host", default="127.0.0.1")
    serve.add_argument("--port", type=int, default=8080)
    serve.set_defaults(func=cmd_serve)
    return parser


def main() -> int:
    args = build_parser().parse_args()
    try:
        return int(args.func(args))
    except KeyboardInterrupt:
        return 130
    except Exception as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
