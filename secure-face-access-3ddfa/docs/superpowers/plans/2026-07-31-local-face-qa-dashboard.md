# Local Face QA Dashboard Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Build a standalone CustomTkinter desktop dashboard that reuses the existing face-access core for live webcam/RTSP QA, guided encrypted enrollment, dry-run-by-default attendance, session-only tuning, and explicit report/snapshot export.

**Architecture:** Keep capture and inference off the Tk thread, exchange only the latest frame, and send bounded structured results to a controller polled through `after()`. Extend `src/face_access` with side-effect-free detailed evaluation and transactional persistence seams; keep diagnostics, session tuning, metrics, enrollment, attendance gating, export, and UI orchestration in the new root `app/` package.

**Tech Stack:** Python 3.10–3.12, CustomTkinter 6.0.0, Tk 8.6, Pillow 12.2.0, OpenCV 4.10, NumPy 1.26, 3DDFA_V2, SFace, SQLAlchemy 2.0, PyYAML 6.0, pytest 8.3.

## Global Constraints

- Launch from the repository root with `.venv/bin/python -m app --config config.yaml`.
- Dashboard source defaults are session-only `640×480`; never modify `config.yaml`.
- Target at least 15 FPS when hardware permits, but display measured FPS and warn below target.
- Latest-frame buffer capacity is exactly one; stale frames are replaced, not queued.
- Tk widgets and image objects are touched only by the Tk main thread.
- Attendance is off on every launch and requires the `Ghi attendance` switch.
- Uncalibrated matches use `matched_test`; cooldown survives source reconnects and toggle changes within the app run.
- Enrollment accepts exactly eight valid samples: 2 front, 2 left, 2 right, 1 near, and 1 far.
- Enrollment persists the person and all templates in one transaction only after explicit save.
- Never automatically save images, crops, or video.
- Only encrypted templates, explicitly enabled attendance rows, and numeric QA data may be retained.
- JSON, CSV, proposed YAML, and PNG are written only after an explicit export/snapshot action.
- Reports and logs exclude embeddings, keys, ciphertext, database credentials, and unredacted RTSP credentials.
- The GUI displays degraded diagnostics and disables dependent controls; it never installs, builds, downloads, changes permissions, or repairs configuration.
- Physical door actuation is not exposed by the dashboard.
- Real display, camera, RTSP, and achieved FPS remain runtime evidence and cannot be claimed from headless tests.

---

## Planned File Map

### Existing core files to modify

- `pyproject.toml`: pin CustomTkinter and Pillow as direct runtime dependencies.
- `requirements-3ddfa.txt`: keep only the native-build dependency that is not installed elsewhere.
- `scripts/setup_env.sh`: install native-build requirements before 3DDFA bootstrap.
- `scripts/bootstrap_3ddfa.sh`: reject a masked build failure by importing `cpu_nms`.
- `src/face_access/threeddfa.py`: expose isolated native-runtime validation.
- `src/face_access/cli.py`: make `validate-assets` prove native readiness.
- `src/face_access/domain.py`: expose the second-best distinct identity in match results.
- `src/face_access/matching.py`: score ambiguity by identity, not by template.
- `src/face_access/attendance.py`: separate cooldown eligibility from successful-record marking.
- `src/face_access/quality.py`: return every numeric gate result.
- `src/face_access/tracking.py`: expose current consensus-hit progress without changing the decision rule.
- `src/face_access/liveness.py`: expose challenge stage/total progress for the inspector.
- `src/face_access/pipeline.py`: add side-effect-free detailed frame evaluation and preserve the legacy wrapper.
- `src/face_access/repository.py`: add transactional eight-template enrollment.
- `src/face_access/runtime.py`: allow repository construction without schema mutation for diagnostics.
- `README.md`: document dashboard setup, diagnostics, safety defaults, and desktop smoke test.

### New core file

- `src/face_access/evaluation.py`: immutable detailed frame, face, timing, consensus, and attendance-candidate contracts.

### New application files

- `app/__init__.py`: package version and public entrypoint metadata.
- `app/__main__.py`: CLI arguments, controller creation, and Tk startup.
- `app/models.py`: state, capability, session-tuning, source, and UI-event types.
- `app/redaction.py`: shared URL and diagnostic secret redaction helpers.
- `app/diagnostics.py`: read-only checks and capability matrix.
- `app/workers.py`: latest-frame buffer plus capture and inference workers.
- `app/metrics.py`: bounded numeric session observations and baseline/session comparison.
- `app/reporting.py`: atomic redacted JSON, CSV, proposed YAML, and manual PNG export.
- `app/enrollment.py`: guided eight-slot enrollment state machine.
- `app/attendance.py`: dry-run/write cooldowns and explicit persistence gate.
- `app/controller.py`: application state machine and subsystem orchestration.
- `app/ui/__init__.py`: UI package marker.
- `app/ui/live_view.py`: overlay renderer and Tk image presentation.
- `app/ui/inspector.py`: per-track metrics and session-tuning controls.
- `app/ui/diagnostics.py`: check list and capability explanations.
- `app/ui/enrollment.py`: person selection and enrollment progress dialog.
- `app/ui/dashboard.py`: B+ 70/30 desktop layout and `after()` polling loop.

### New tests

- `tests/test_runtime_readiness.py`
- `tests/test_evaluation_pipeline.py`
- `tests/test_repository_enrollment.py`
- `tests/test_app_diagnostics.py`
- `tests/test_app_workers.py`
- `tests/test_app_metrics_reporting.py`
- `tests/test_app_enrollment.py`
- `tests/test_app_attendance_controller.py`
- `tests/test_app_ui_rendering.py`
- `tests/test_app_integration.py`

---

## Execution Preflight

Before Task 1, invoke `superpowers:using-git-worktrees` and create an isolated feature worktree from commit `e0898e0`. The current checkout keeps runtime assets outside Git, so the worktree must reuse them without copying or committing them:

```bash
test -x /home/huynn/secure-face-access-3ddfa/.venv/bin/python
test -d /home/huynn/secure-face-access-3ddfa/third_party/3DDFA_V2/.git
test -f /home/huynn/secure-face-access-3ddfa/config.yaml
```

Inside the selected worktree, create only ignored runtime links after confirming each destination is absent:

```bash
ln -s /home/huynn/secure-face-access-3ddfa/.venv .venv
ln -s /home/huynn/secure-face-access-3ddfa/config.yaml config.yaml
ln -s /home/huynn/secure-face-access-3ddfa/third_party/3DDFA_V2 third_party/3DDFA_V2
ln -s /home/huynn/secure-face-access-3ddfa/models/face_recognition_sface_2021dec.onnx models/face_recognition_sface_2021dec.onnx
ln -s /home/huynn/secure-face-access-3ddfa/secrets/master_key.b64 secrets/master_key.b64
ln -s /home/huynn/secure-face-access-3ddfa/data/face_access.db data/face_access.db
```

If an optional runtime file is absent, omit only that link and let diagnostics prove the missing capability. Do not replace an existing path. Run the baseline:

```bash
.venv/bin/pytest -q
```

Expected: `20 passed` before implementation.

---

### Task 1: Pin GUI Dependencies and Make 3DDFA Native Readiness Observable

**Files:**
- Modify: `pyproject.toml:13-31`
- Modify: `requirements-3ddfa.txt:1-4`
- Modify: `scripts/setup_env.sh:11-16`
- Modify: `scripts/bootstrap_3ddfa.sh:25-32`
- Modify: `src/face_access/threeddfa.py:24-34`
- Modify: `src/face_access/cli.py:74-85`
- Create: `tests/test_runtime_readiness.py`
- Modify: `tests/test_threeddfa_assets.py`

**Interfaces:**
- Consumes: existing `validate_3ddfa_assets(root: Path, config_file: str) -> list[str]`.
- Produces: `validate_3ddfa_runtime(root: Path, *, timeout_seconds: float = 20.0) -> list[str]`; an empty list means the native NMS import passed.

- [ ] **Step 1: Write failing tests for native readiness and CLI validation**

```python
# tests/test_runtime_readiness.py
from pathlib import Path
from subprocess import CompletedProcess

from face_access import threeddfa


def test_validate_runtime_reports_cpu_nms_import_failure(monkeypatch, tmp_path: Path) -> None:
    def fake_run(*args, **kwargs):
        return CompletedProcess(args=args[0], returncode=1, stdout="", stderr="No module named cpu_nms")

    monkeypatch.setattr(threeddfa.subprocess, "run", fake_run)
    errors = threeddfa.validate_3ddfa_runtime(tmp_path)
    assert errors == ["3DDFA native runtime unavailable: No module named cpu_nms"]


def test_validate_runtime_accepts_success(monkeypatch, tmp_path: Path) -> None:
    def fake_run(*args, **kwargs):
        return CompletedProcess(args=args[0], returncode=0, stdout="cpu_nms import ok\n", stderr="")

    monkeypatch.setattr(threeddfa.subprocess, "run", fake_run)
    assert threeddfa.validate_3ddfa_runtime(tmp_path) == []
```

Add this CLI regression in `tests/test_threeddfa_assets.py`:

```python
def test_validate_assets_fails_when_native_runtime_is_missing(monkeypatch, capsys, tmp_path):
    config = SimpleNamespace(
        three_ddfa=SimpleNamespace(root=tmp_path, config_file="config.yml"),
        recognition=SimpleNamespace(model_path=tmp_path / "sface.onnx"),
    )
    monkeypatch.setattr(cli, "_config", lambda path: config)
    monkeypatch.setattr(cli, "validate_3ddfa_assets", lambda root, config_file: [])
    monkeypatch.setattr(cli, "validate_3ddfa_runtime", lambda root: ["cpu_nms missing"])
    config.recognition.model_path.touch()
    assert cli.cmd_validate_assets(SimpleNamespace(config="config.yaml")) == 2
    assert "cpu_nms missing" in capsys.readouterr().err
```

- [ ] **Step 2: Run the focused tests and confirm the missing interface**

Run:

```bash
.venv/bin/pytest tests/test_runtime_readiness.py tests/test_threeddfa_assets.py -q
```

Expected: collection or assertion failure because `validate_3ddfa_runtime` does not exist and CLI validation only checks files.

- [ ] **Step 3: Implement isolated runtime validation**

Add to `src/face_access/threeddfa.py`:

```python
import subprocess


def validate_3ddfa_runtime(root: Path, *, timeout_seconds: float = 20.0) -> list[str]:
    resolved = root.expanduser().resolve()
    probe = (
        "import sys\n"
        "sys.path.insert(0, sys.argv[1])\n"
        "from FaceBoxes.utils.nms.cpu_nms import cpu_nms\n"
        "assert callable(cpu_nms)\n"
        "print('cpu_nms import ok')\n"
    )
    try:
        result = subprocess.run(
            [sys.executable, "-c", probe, str(resolved)],
            cwd=resolved,
            check=False,
            capture_output=True,
            text=True,
            timeout=timeout_seconds,
        )
    except (OSError, subprocess.TimeoutExpired) as exc:
        return [f"3DDFA native runtime unavailable: {type(exc).__name__}: {exc}"]
    if result.returncode == 0:
        return []
    detail = (result.stderr or result.stdout).strip().splitlines()
    message = detail[-1] if detail else f"probe exited {result.returncode}"
    return [f"3DDFA native runtime unavailable: {message}"]
```

Update `cmd_validate_assets()` to call the runtime probe only after file checks pass and to print `all required model assets and native modules are ready` only when both checks are empty.

- [ ] **Step 4: Pin and install GUI/native-build dependencies outside the GUI**

Set direct dependencies in `pyproject.toml`:

```toml
  "customtkinter==6.0.0",
  "Pillow==12.2.0",
```

Reduce `requirements-3ddfa.txt` to:

```text
# PyTorch CPU is installed separately by setup_env.sh.
Cython==0.29.37
```

Add before the editable install in `scripts/setup_env.sh`:

```bash
.venv/bin/pip install -r requirements-3ddfa.txt
```

Install into the current environment as an explicit terminal action:

```bash
.venv/bin/pip install -e '.[dev]'
.venv/bin/pip install -r requirements-3ddfa.txt
```

- [ ] **Step 5: Make bootstrap fail after a masked native build failure**

Append immediately after the upstream `build.sh` subshell:

```bash
(
  cd "$UPSTREAM"
  "$VENV_PY" - <<'PY'
from FaceBoxes.utils.nms.cpu_nms import cpu_nms, cpu_soft_nms

assert callable(cpu_nms)
assert callable(cpu_soft_nms)
print("3DDFA native cpu_nms import ok")
PY
)
```

The GUI must only display `./scripts/bootstrap_3ddfa.sh` as guidance; it must not invoke it.

- [ ] **Step 6: Verify dependency and runtime behavior**

Run:

```bash
.venv/bin/python -c "from importlib.metadata import version; import customtkinter, PIL.ImageTk; print(version('customtkinter'))"
.venv/bin/pytest tests/test_runtime_readiness.py tests/test_threeddfa_assets.py -q
.venv/bin/face-access --config config.yaml validate-assets
```

Expected: imports pass; tests pass; `validate-assets` fails before the native module is repaired and includes `cpu_nms` in the diagnostic message. Run `./scripts/bootstrap_3ddfa.sh` from the terminal, then rerun validation and require exit code `0`.

- [ ] **Step 7: Commit**

```bash
git add pyproject.toml requirements-3ddfa.txt scripts/setup_env.sh scripts/bootstrap_3ddfa.sh src/face_access/threeddfa.py src/face_access/cli.py tests/test_runtime_readiness.py tests/test_threeddfa_assets.py
git commit -m "fix: validate 3ddfa native runtime"
```

---

### Task 2: Correct Identity-Level Matching and Transaction-Safe Cooldown

**Files:**
- Modify: `src/face_access/domain.py:44-53`
- Modify: `src/face_access/matching.py:31-62`
- Modify: `src/face_access/attendance.py:6-19`
- Modify: `tests/test_matching.py`
- Modify: `tests/test_liveness_attendance.py`

**Interfaces:**
- Produces: `MatchResult.second_best_person_id: str | None`.
- Produces: `AttendanceCooldown.is_eligible(...) -> bool` and `AttendanceCooldown.mark_recorded(...) -> None`.
- Preserves: `AttendanceCooldown.should_record(...) -> bool` for CLI compatibility.

- [ ] **Step 1: Add failing identity and cooldown tests**

```python
def test_same_person_templates_do_not_create_false_ambiguity() -> None:
    matcher = Matcher(cosine_threshold=0.7, second_best_margin=0.1)
    templates = [
        TemplateRecord("p1", "Alice", "a-front", normalize_embedding(np.array([1.0, 0.0]))),
        TemplateRecord("p1", "Alice", "a-left", normalize_embedding(np.array([0.99, 0.01]))),
        TemplateRecord("p2", "Bob", "b-front", normalize_embedding(np.array([0.0, 1.0]))),
    ]
    result = matcher.match(normalize_embedding(np.array([1.0, 0.0])), templates)
    assert result.matched is True
    assert result.person_id == "p1"
    assert result.second_best_person_id == "p2"


def test_cooldown_only_advances_after_successful_record() -> None:
    cooldown = AttendanceCooldown(seconds=60)
    t0 = datetime(2026, 7, 31, 10, 0, tzinfo=UTC)
    assert cooldown.is_eligible("p1", "entry", t0) is True
    assert cooldown.is_eligible("p1", "entry", t0 + timedelta(seconds=1)) is True
    cooldown.mark_recorded("p1", "entry", t0 + timedelta(seconds=1))
    assert cooldown.is_eligible("p1", "entry", t0 + timedelta(seconds=2)) is False
```

- [ ] **Step 2: Run focused tests**

Run:

```bash
.venv/bin/pytest tests/test_matching.py tests/test_liveness_attendance.py -q
```

Expected: failures for the missing field/methods and the same-person ambiguity.

- [ ] **Step 3: Group scores by distinct identity**

Add `second_best_person_id: Optional[str] = None` as the final field of `MatchResult`. Replace template-level sorting with:

```python
best_by_person: dict[str, tuple[float, TemplateRecord]] = {}
for score, template in scored:
    previous = best_by_person.get(template.person_id)
    if previous is None or score > previous[0]:
        best_by_person[template.person_id] = (score, template)

ranked = sorted(best_by_person.values(), key=lambda item: item[0], reverse=True)
best_score, best_template = ranked[0]
second_best = ranked[1][0] if len(ranked) > 1 else -1.0
second_person = ranked[1][1].person_id if len(ranked) > 1 else None
```

Use `len(ranked) > 1` for the ambiguity check and set `second_best_person_id=second_person` in every return after scoring.

- [ ] **Step 4: Split cooldown check from commit**

Implement:

```python
def is_eligible(self, person_id: str, event_type: str, occurred_at: datetime) -> bool:
    previous = self._last.get((person_id, event_type))
    return previous is None or occurred_at - previous >= self._cooldown

def mark_recorded(self, person_id: str, event_type: str, occurred_at: datetime) -> None:
    self._last[(person_id, event_type)] = occurred_at

def should_record(self, person_id: str, event_type: str, occurred_at: datetime) -> bool:
    if not self.is_eligible(person_id, event_type, occurred_at):
        return False
    self.mark_recorded(person_id, event_type, occurred_at)
    return True
```

- [ ] **Step 5: Run tests and commit**

```bash
.venv/bin/pytest tests/test_matching.py tests/test_liveness_attendance.py -q
git add src/face_access/domain.py src/face_access/matching.py src/face_access/attendance.py tests/test_matching.py tests/test_liveness_attendance.py
git commit -m "fix: match distinct identities and commit cooldown safely"
```

---

### Task 3: Add Complete Quality Metrics and Side-Effect-Free Frame Evaluation

**Files:**
- Create: `src/face_access/evaluation.py`
- Modify: `src/face_access/quality.py:11-56`
- Modify: `src/face_access/tracking.py:73-99`
- Modify: `src/face_access/liveness.py:13-59`
- Modify: `src/face_access/pipeline.py:24-149`
- Create: `tests/test_evaluation_pipeline.py`
- Modify: `tests/test_vision_authorization.py`
- Modify: `tests/test_liveness_attendance.py`
- Modify: `tests/test_tracking_consensus.py`

**Interfaces:**
- Produces: immutable `QualityCheck`, `StageTimings`, `AttendanceCandidate`, `FaceEvaluation`, and `FrameEvaluation`.
- Produces: `RecognitionPipeline.evaluate(frame_bgr, *, frame_id, captured_monotonic, embedding_sink=None) -> FrameEvaluation` with no repository writes.
- Produces: `RecognitionPipeline.apply_recognition_config(recognition: RecognitionConfig) -> None`, called only on the inference worker.
- Preserves: `RecognitionPipeline.process(frame_bgr) -> list[FaceDecision]` as the explicit legacy attendance-writing wrapper.

- [ ] **Step 1: Write deterministic fake-core tests**

Create fakes whose analyzer returns one `FaceGeometry`, recognizer returns `[1, 0]`, and repository tracks `record_event()` calls. Test:

```python
def test_evaluate_returns_landmarks_pose_quality_match_and_no_write(pipeline, repository, sharp_frame):
    result = pipeline.evaluate(sharp_frame, frame_id=7, captured_monotonic=10.0)
    face = result.faces[0]
    assert result.frame_id == 7
    assert face.track_id == 1
    assert len(face.landmarks) == 68
    assert face.pose_deg == (0.0, 0.0, 0.0)
    assert face.quality.passed is True
    assert face.match is not None
    assert face.match.best_score == pytest.approx(1.0)
    assert face.consensus_required == 3
    assert face.liveness is not None
    assert face.liveness.total_stages == 3
    assert repository.recorded == []


def test_quality_result_contains_every_gate(sharp_frame, geometry):
    result = QualityGate(
        min_face_size=96,
        max_abs_yaw=35,
        max_abs_pitch=25,
        max_abs_roll=25,
        blur_variance_threshold=50,
    ).evaluate(sharp_frame, geometry)
    assert [check.name for check in result.checks] == [
        "face_size", "yaw", "pitch", "roll", "crop", "blur"
    ]
```

Add:

```python
def test_legacy_process_records_matched_test_after_consensus(pipeline, repository, sharp_frame):
    for _ in range(pipeline.recognition.temporal_hits):
        pipeline.process(sharp_frame)
    assert len(repository.recorded) == 1
    assert repository.recorded[0]["decision"] == "matched_test"


def test_repository_failure_still_exposes_geometry_and_enrollment_embedding(
    make_pipeline, sharp_frame
):
    collected: dict[int, np.ndarray] = {}
    pipeline = make_pipeline(repository=None)
    result = pipeline.evaluate(
        sharp_frame,
        frame_id=1,
        captured_monotonic=1.0,
        embedding_sink=lambda track_id, vector: collected.__setitem__(track_id, vector.copy()),
    )
    assert result.faces[0].quality.passed is True
    assert result.faces[0].liveness is not None
    assert result.faces[0].match is None
    assert set(collected) == {1}


def test_recognizer_failure_keeps_geometry_quality(make_pipeline, sharp_frame):
    pipeline = make_pipeline(recognizer=None)
    result = pipeline.evaluate(sharp_frame, frame_id=1, captured_monotonic=1.0)
    assert result.faces[0].quality.passed is True
    assert result.faces[0].error == "recognizer_unavailable"
```

- [ ] **Step 2: Run the new tests**

```bash
.venv/bin/pytest tests/test_evaluation_pipeline.py tests/test_vision_authorization.py -q
```

Expected: import failures for the new contracts and assertion failure because `process()` is the only path.

- [ ] **Step 3: Define serialization-safe evaluation contracts**

Create `src/face_access/evaluation.py`:

```python
from __future__ import annotations

from dataclasses import dataclass
from datetime import datetime

from .domain import MatchResult
from .liveness import LivenessResult
from .quality import QualityResult


@dataclass(frozen=True, slots=True)
class StageTimings:
    analysis_seconds: float
    recognition_seconds: float
    total_seconds: float


@dataclass(frozen=True, slots=True)
class AttendanceCandidate:
    person_id: str
    display_name: str
    event_type: str
    decision: str
    score: float
    liveness: str
    reason: str
    occurred_at: datetime


@dataclass(frozen=True, slots=True)
class FaceEvaluation:
    track_id: int
    box: tuple[int, int, int, int]
    detector_score: float
    landmarks: tuple[tuple[float, float], ...]
    pose_deg: tuple[float, float, float]
    quality: QualityResult
    match: MatchResult | None
    consensus_hits: int
    consensus_required: int
    liveness: LivenessResult | None
    attendance_candidate: AttendanceCandidate | None
    error: str | None


@dataclass(frozen=True, slots=True)
class FrameEvaluation:
    frame_id: int
    captured_monotonic: float
    started_monotonic: float
    finished_monotonic: float
    width: int
    height: int
    faces: tuple[FaceEvaluation, ...]
    decisions: tuple["FaceDecision", ...]
    timings: StageTimings
    warnings: tuple[str, ...] = ()

    @property
    def inference_seconds(self) -> float:
        return self.finished_monotonic - self.started_monotonic
```

Use `TYPE_CHECKING` for `FaceDecision` so `evaluation.py` and `pipeline.py` do not form a runtime cycle.

- [ ] **Step 4: Make quality evaluation exhaustive**

Add:

```python
@dataclass(frozen=True, slots=True)
class QualityCheck:
    name: str
    passed: bool
    value: float | bool
    threshold: float | bool
    reason: str


@dataclass(frozen=True, slots=True)
class QualityResult:
    passed: bool
    reason: str
    blur_variance: float
    face_size: float
    crop_valid: bool
    checks: tuple[QualityCheck, ...]
```

Compute crop bounds and blur when the crop is valid, build all six checks in the stable order from the test, and choose the first failed check's reason. Do not return early.

- [ ] **Step 5: Expose consensus and liveness progress**

Add to `TemporalConsensus`:

```python
def hits(self, track_id: int, person_id: str | None) -> int:
    if person_id is None:
        return 0
    return sum(
        1
        for item in self._history.get(track_id, ())
        if item.matched and item.person_id == person_id
    )
```

Extend `LivenessResult` with `stage: int` and `total_stages: int = 3`. Return stage `1` while requesting center/left, stage `2` while requesting right, and stage `3` on pass. Timeout returns stage `0`. Update its existing test to assert the sequence ends at `3/3`.

- [ ] **Step 6: Refactor pipeline into pure evaluation plus legacy wrapper**

Allow degraded construction:

```python
def __init__(
    self,
    *,
    config: AppConfig,
    repository: FaceRepository | None,
    analyzer: ThreeDdfaAdapter,
    recognizer: SFaceRecognizer | None,
) -> None:
    self.repository = repository
    self.recognizer = recognizer
    self.apply_recognition_config(config.recognition)
```

`apply_recognition_config()` rebuilds `Matcher`, `QualityGate`, and `TemporalConsensus`, then resets `IoUTracker` and `PoseChallenge`. It stores the immutable recognition override on `self.recognition` and never replaces or writes `self.config`.

Implement:

```python
def evaluate(
    self,
    frame_bgr: np.ndarray,
    *,
    frame_id: int,
    captured_monotonic: float,
    embedding_sink: Callable[[int, np.ndarray], None] | None = None,
) -> FrameEvaluation:
    started = time.monotonic()
    self.refresh_templates()
    analysis_started = time.monotonic()
    geometries = self.analyzer.analyze(frame_bgr)
    analysis_seconds = time.monotonic() - analysis_started
    tracked = self.tracker.update([item.box for item in geometries])
    faces: list[FaceEvaluation] = []
    decisions: list[FaceDecision] = []
    recognition_seconds = 0.0
    for tracked_face, geometry in zip(tracked, geometries):
        face, decision, elapsed = self._evaluate_face(
            frame_bgr,
            tracked_face.track_id,
            geometry,
            embedding_sink=embedding_sink,
        )
        faces.append(face)
        decisions.append(decision)
        recognition_seconds += elapsed
    height, width = frame_bgr.shape[:2]
    finished = time.monotonic()
    return FrameEvaluation(
        frame_id=frame_id,
        captured_monotonic=captured_monotonic,
        started_monotonic=started,
        finished_monotonic=finished,
        width=width,
        height=height,
        faces=tuple(faces),
        decisions=tuple(decisions),
        timings=StageTimings(
            analysis_seconds=analysis_seconds,
            recognition_seconds=recognition_seconds,
            total_seconds=finished - started,
        ),
        warnings=("repository_unavailable",) if self.repository is None else (),
    )
```

`refresh_templates()` returns immediately with an empty template list when `repository is None`. `_evaluate_face()`:

- always computes geometry, complete quality metrics, liveness, and immutable landmarks;
- sets `error="recognizer_unavailable"` and skips recognition when `recognizer is None`;
- calls `embedding_sink(track_id, embedding.copy())` only when a quality-passing embedding was extracted;
- matches only when the repository is available;
- reports consensus hits through `TemporalConsensus.hits()`;
- creates an `AttendanceCandidate` only after consensus, resolving `display_name` from the template whose `person_id` equals the consensus identity rather than assuming the current frame's winner is identical.

It never calls `record_event()`. No embedding is added to `FaceEvaluation` or `FrameEvaluation`.

Normalize landmarks for display with:

```python
points = np.asarray(geometry.landmarks, dtype=np.float32)
if points.shape[0] in (2, 3):
    points = points[:2, :].T
else:
    points = points[:, :2]
landmarks = tuple((float(x), float(y)) for x, y in points[:68])
```

Preserve CLI behavior:

```python
def process(self, frame_bgr: np.ndarray) -> list[FaceDecision]:
    result = self.evaluate(
        frame_bgr,
        frame_id=0,
        captured_monotonic=time.monotonic(),
    )
    for face in result.faces:
        candidate = face.attendance_candidate
        if candidate is None:
            continue
        if self.cooldown.should_record(candidate.person_id, candidate.event_type, candidate.occurred_at):
            assert self.repository is not None
            self.repository.record_event(
                person_id=candidate.person_id,
                camera_id=self.config.camera.camera_id,
                event_type=candidate.event_type,
                decision=candidate.decision,
                score=candidate.score,
                liveness=candidate.liveness,
                reason=candidate.reason,
                occurred_at=candidate.occurred_at,
            )
    return list(result.decisions)
```

- [ ] **Step 7: Verify pure and legacy paths**

```bash
.venv/bin/pytest tests/test_evaluation_pipeline.py tests/test_vision_authorization.py tests/test_liveness_attendance.py tests/test_tracking_consensus.py -q
```

Expected: all focused tests pass; `evaluate()` records nothing and `process()` remains compatible.

- [ ] **Step 8: Commit**

```bash
git add src/face_access/evaluation.py src/face_access/quality.py src/face_access/tracking.py src/face_access/liveness.py src/face_access/pipeline.py tests/test_evaluation_pipeline.py tests/test_vision_authorization.py tests/test_liveness_attendance.py tests/test_tracking_consensus.py
git commit -m "feat: expose detailed side-effect-free frame evaluation"
```

---

### Task 4: Make Eight-Template Enrollment Transactional

**Files:**
- Modify: `src/face_access/repository.py:25-92`
- Modify: `src/face_access/runtime.py:9-20`
- Create: `tests/test_repository_enrollment.py`
- Modify: `tests/test_repository.py`

**Interfaces:**
- Produces: `EnrollmentCommit(person_id: str, template_ids: tuple[str, ...])`.
- Produces: `FaceRepository.enroll_templates(...) -> EnrollmentCommit`.
- Produces: `build_repository(config, *, create_schema: bool = True) -> FaceRepository`.

- [ ] **Step 1: Write commit and rollback tests**

```python
def test_bulk_enrollment_creates_person_and_eight_encrypted_templates(repository):
    vectors = [np.eye(8, dtype=np.float32)[index] for index in range(8)]
    result = repository.enroll_templates(
        embeddings=vectors,
        model_name="sface",
        model_version="2021dec",
        employee_code="EMP-008",
        display_name="Eight Samples",
    )
    assert len(result.template_ids) == 8
    assert len(repository.list_active_templates()) == 8
    assert all(row.person_id == result.person_id for row in repository.list_active_templates())


def test_bulk_enrollment_rolls_back_person_when_insert_fails(repository, monkeypatch):
    original = repository._profile_row
    calls = 0

    def fail_second(*args, **kwargs):
        nonlocal calls
        calls += 1
        if calls == 2:
            raise RuntimeError("injected enrollment failure")
        return original(*args, **kwargs)

    monkeypatch.setattr(repository, "_profile_row", fail_second)
    with pytest.raises(RuntimeError, match="injected"):
        repository.enroll_templates(
            embeddings=[np.array([1.0, 0.0]), np.array([0.0, 1.0])],
            model_name="sface",
            model_version="2021dec",
            employee_code="EMP-ROLLBACK",
            display_name="Rollback",
        )
    assert all(row["employee_code"] != "EMP-ROLLBACK" for row in repository.list_people())
```

Add:

```python
def test_bulk_enrollment_supports_existing_active_person(repository):
    person_id = repository.create_person("EMP-EXISTING", "Existing")
    result = repository.enroll_templates(
        person_id=person_id,
        embeddings=[np.eye(8, dtype=np.float32)[index] for index in range(8)],
        model_name="sface",
        model_version="2021dec",
    )
    assert result.person_id == person_id
    assert len(result.template_ids) == 8


def test_bulk_enrollment_rejects_deactivated_person(repository):
    person_id = repository.create_person("EMP-INACTIVE", "Inactive")
    repository.deactivate_person(person_id)
    with pytest.raises(ValueError, match="deactivated"):
        repository.enroll_templates(
            person_id=person_id,
            embeddings=[np.array([1.0, 0.0], dtype=np.float32)],
            model_name="sface",
            model_version="2021dec",
        )
```

- [ ] **Step 2: Run focused repository tests**

```bash
.venv/bin/pytest tests/test_repository.py tests/test_repository_enrollment.py -q
```

Expected: import failure for `EnrollmentCommit` and missing `enroll_templates`.

- [ ] **Step 3: Implement one-transaction persistence**

Add:

```python
@dataclass(frozen=True, slots=True)
class EnrollmentCommit:
    person_id: str
    template_ids: tuple[str, ...]
```

Factor encrypted row creation into `_profile_row(person_id, vector, model_name, model_version)`. Implement `enroll_templates()` so it:

```python
vectors = [normalize_embedding(item) for item in embeddings]
if not vectors:
    raise ValueError("at least one embedding is required")
if person_id is None and (not employee_code or not display_name):
    raise ValueError("new enrollment requires employee_code and display_name")

with self._database.session() as session, session.begin():
    resolved_person_id = person_id or str(uuid4())
    person = session.get(PersonRow, resolved_person_id) if person_id else None
    if person_id and person is None:
        raise KeyError(f"person not found: {person_id}")
    if person is not None and not person.active:
        raise ValueError("cannot enroll a deactivated person")
    if person is None:
        session.add(PersonRow(
            id=resolved_person_id,
            employee_code=employee_code.strip(),
            display_name=display_name.strip(),
            active=True,
        ))
    rows = [
        self._profile_row(resolved_person_id, vector, model_name, model_version)
        for vector in vectors
    ]
    session.add_all(rows)
return EnrollmentCommit(resolved_person_id, tuple(row.id for row in rows))
```

Keep `add_template()` as a one-vector wrapper over `enroll_templates()` for API compatibility.

- [ ] **Step 4: Allow diagnostics to avoid schema creation**

Change:

```python
def build_repository(config: AppConfig, *, create_schema: bool = True) -> FaceRepository:
    key = load_master_key(
        config.security.master_key_file,
        require_private_permissions=config.security.require_private_key_permissions,
    )
    database = Database(config.database.url)
    if create_schema:
        database.create_schema()
    return FaceRepository(database, TemplateCipher(key))
```

- [ ] **Step 5: Verify and commit**

```bash
.venv/bin/pytest tests/test_repository.py tests/test_repository_enrollment.py -q
git add src/face_access/repository.py src/face_access/runtime.py tests/test_repository.py tests/test_repository_enrollment.py
git commit -m "feat: persist enrollment templates transactionally"
```

---

### Task 5: Define App State, Session Tuning, and Read-Only Diagnostics

**Files:**
- Create: `app/__init__.py`
- Create: `app/models.py`
- Create: `app/redaction.py`
- Create: `app/diagnostics.py`
- Create: `tests/test_app_diagnostics.py`

**Interfaces:**
- Produces: `AppState`, `Capability`, `SourceSpec`, `SessionTuning`, `DiagnosticCheck`, `DiagnosticReport`, and `RuntimeResources`.
- Produces: `sanitize_source(value: str) -> str`.
- Produces: `run_diagnostics(config_path: Path) -> RuntimeResources`.

- [ ] **Step 1: Write degraded-startup tests**

```python
def test_missing_config_returns_diagnostic_only(tmp_path):
    resources = run_diagnostics(tmp_path / "missing.yaml")
    assert resources.config is None
    assert resources.report.state is AppState.DIAGNOSTIC_ONLY
    assert resources.report.enabled(Capability.LIVE_SOURCE) is True
    assert resources.report.enabled(Capability.GEOMETRY) is False


def test_native_nms_failure_disables_geometry_dependencies(monkeypatch, valid_config):
    monkeypatch.setattr("app.diagnostics.validate_3ddfa_runtime", lambda root: ["cpu_nms missing"])
    resources = run_diagnostics(valid_config)
    assert resources.report.enabled(Capability.GEOMETRY) is False
    assert resources.report.enabled(Capability.RECOGNITION) is False
    assert resources.report.enabled(Capability.ENROLLMENT) is False
    assert any(check.code == "3ddfa_native" and check.status == "FAIL" for check in resources.report.checks)


def test_diagnostics_does_not_create_database_schema(monkeypatch, valid_config):
    def forbidden():
        raise AssertionError("create_schema must not run")
    monkeypatch.setattr(Database, "create_schema", forbidden)
    run_diagnostics(valid_config)
```

- [ ] **Step 2: Run the diagnostics tests**

```bash
.venv/bin/pytest tests/test_app_diagnostics.py -q
```

Expected: import failure because `app.models` and `app.diagnostics` do not exist.

- [ ] **Step 3: Define immutable app models**

Use:

```python
class AppState(str, Enum):
    IDLE = "idle"
    STARTING = "starting"
    LIVE_DRY_RUN = "live_dry_run"
    LIVE_RECORDING = "live_recording"
    STOPPING = "stopping"
    ENROLLING = "enrolling"
    DIAGNOSTIC_ONLY = "diagnostic_only"
    ERROR = "error"


class Capability(str, Enum):
    LIVE_SOURCE = "live_source"
    GEOMETRY = "geometry"
    RECOGNITION = "recognition"
    ENROLLMENT = "enrollment"
    ATTENDANCE = "attendance"
    EXPORT_NUMERIC = "export_numeric"
    SNAPSHOT = "snapshot"


@dataclass(frozen=True, slots=True)
class SourceSpec:
    value: str
    camera_id: str
    width: int = 640
    height: int = 480


@dataclass(frozen=True, slots=True)
class SessionTuning:
    cosine_threshold: float
    second_best_margin: float
    min_face_size: int
    blur_variance_threshold: float
    max_abs_yaw: float
    max_abs_pitch: float
    max_abs_roll: float
    temporal_window: int
    temporal_hits: int

    @classmethod
    def from_config(cls, value: RecognitionConfig) -> "SessionTuning":
        return cls(
            cosine_threshold=value.cosine_threshold,
            second_best_margin=value.second_best_margin,
            min_face_size=value.min_face_size,
            blur_variance_threshold=value.blur_variance_threshold,
            max_abs_yaw=value.max_abs_yaw,
            max_abs_pitch=value.max_abs_pitch,
            max_abs_roll=value.max_abs_roll,
            temporal_window=value.temporal_window,
            temporal_hits=value.temporal_hits,
        )

    def validate(self) -> None:
        if not -1.0 <= self.cosine_threshold <= 1.0:
            raise ValueError("cosine_threshold must be in [-1, 1]")
        if not 0.0 <= self.second_best_margin <= 2.0:
            raise ValueError("second_best_margin must be in [0, 2]")
        if self.min_face_size < 1:
            raise ValueError("min_face_size must be positive")
        if self.blur_variance_threshold < 0.0:
            raise ValueError("blur_variance_threshold must be non-negative")
        if not all(
            0.0 < value <= 180.0
            for value in (self.max_abs_yaw, self.max_abs_pitch, self.max_abs_roll)
        ):
            raise ValueError("pose limits must be in (0, 180]")
        if self.temporal_window < 1 or self.temporal_window > 300:
            raise ValueError("temporal_window must be in [1, 300]")
        if self.temporal_hits < 1 or self.temporal_hits > self.temporal_window:
            raise ValueError("temporal_hits must be in [1, temporal_window]")


@dataclass(frozen=True, slots=True)
class DiagnosticCheck:
    code: str
    status: str
    message: str
    detail: str
    affects: frozenset[Capability]


@dataclass(frozen=True, slots=True)
class DiagnosticReport:
    state: AppState
    checks: tuple[DiagnosticCheck, ...]
    capabilities: frozenset[Capability]

    def enabled(self, capability: Capability) -> bool:
        return capability in self.capabilities


@dataclass(slots=True)
class RuntimeResources:
    report: DiagnosticReport
    config: AppConfig | None = None
    analyzer: ThreeDdfaAdapter | None = None
    recognizer: SFaceRecognizer | None = None
    repository: FaceRepository | None = None


@dataclass(frozen=True, slots=True)
class UiEvent:
    kind: str
    payload: object
```

`DiagnosticReport.enabled()` returns membership in a frozen capability set. `RuntimeResources` holds optional `AppConfig`, analyzer, recognizer, and repository without requiring every component to exist.

- [ ] **Step 4: Implement categorized diagnostics**

`run_diagnostics()` must:

1. start with `LIVE_SOURCE`, `EXPORT_NUMERIC`, and `SNAPSHOT`;
2. catch config parse/path errors;
3. check 3DDFA assets, native import, and analyzer initialization;
4. check SFace file and recognizer initialization;
5. load the master key and connect to the database without calling `create_schema`;
6. inspect required table names `persons`, `biometric_profiles`, and `attendance_events`;
7. enable capabilities from their dependencies.

Capability rules are exact:

```python
if analyzer is not None:
    capabilities.add(Capability.GEOMETRY)
if analyzer is not None and recognizer is not None and repository is not None:
    capabilities.add(Capability.RECOGNITION)
    capabilities.add(Capability.ENROLLMENT)
    capabilities.add(Capability.ATTENDANCE)
```

`LIVE_SOURCE`, `EXPORT_NUMERIC`, and `SNAPSHOT` remain available without models; the controller additionally disables snapshot until one rendered frame exists.

Use SQLAlchemy inspection:

```python
database = Database(config.database.url)
with database.engine.connect() as connection:
    connection.execute(text("SELECT 1"))
tables = set(inspect(database.engine).get_table_names())
required = {"persons", "biometric_profiles", "attendance_events"}
if not required.issubset(tables):
    raise RuntimeError(f"database schema missing: {sorted(required - tables)}")
```

Every exception becomes a `DiagnosticCheck` with sanitized `detail`; no check executes installation, schema creation, download, or build code.

Add `sanitize_detail()` to `app/redaction.py` and use it before storing diagnostic text:

```python
def sanitize_detail(value: object, config: AppConfig | None) -> str:
    text_value = str(value)
    if config is not None:
        text_value = text_value.replace(config.database.url, "<database-url-redacted>")
        text_value = text_value.replace(
            str(config.security.master_key_file),
            "<master-key-path-redacted>",
        )
        text_value = text_value.replace(
            config.camera.source,
            sanitize_source(config.camera.source),
        )
    return text_value[:2000]
```

Implement in `app/redaction.py`:

```python
def sanitize_source(value: str) -> str:
    parts = urlsplit(value)
    if not parts.scheme or not parts.netloc:
        return value
    hostname = parts.hostname or ""
    if ":" in hostname and not hostname.startswith("["):
        hostname = f"[{hostname}]"
    try:
        port = f":{parts.port}" if parts.port is not None else ""
    except ValueError:
        port = ""
    return urlunsplit((parts.scheme, f"{hostname}{port}", parts.path, "", ""))
```

Reporting imports this helper in Task 7. Diagnostic guidance is static text such as `./scripts/bootstrap_3ddfa.sh` and `.venv/bin/face-access --config config.yaml validate-assets`.

- [ ] **Step 5: Verify and commit**

```bash
.venv/bin/pytest tests/test_app_diagnostics.py -q
git add app/__init__.py app/models.py app/redaction.py app/diagnostics.py tests/test_app_diagnostics.py
git commit -m "feat: add degraded runtime diagnostics"
```

---

### Task 6: Implement Latest-Frame Capture and Inference Workers

**Files:**
- Modify: `src/face_access/camera.py:58-80`
- Create: `app/workers.py`
- Create: `tests/test_app_workers.py`
- Modify: `tests/test_config_camera.py`

**Interfaces:**
- Consumes: `OpenCvFrameSource`, `FrameEvaluation`.
- Produces: `FramePacket`, internal-only `ResultPacket`, `InferenceCommand`, `WorkerError`, `LatestFrameBuffer`, `CaptureWorker`, and `InferenceWorker`.

- [ ] **Step 1: Write concurrency tests with bounded timeouts**

```python
class FailingEvaluator:
    def __init__(self, error: Exception) -> None:
        self.error = error

    def apply_recognition_config(self, config: RecognitionConfig) -> None:
        return None

    def evaluate(self, packet: FramePacket, *, collect_embeddings: bool) -> ResultPacket:
        raise self.error


def test_latest_frame_overwrites_stale_packet():
    mailbox = LatestFrameBuffer()
    mailbox.put(FramePacket(1, np.zeros((2, 2, 3), np.uint8), 1.0))
    mailbox.put(FramePacket(2, np.ones((2, 2, 3), np.uint8), 2.0))
    packet = mailbox.take(timeout=0.1)
    assert packet.frame_id == 2
    assert mailbox.dropped == 1


def test_capture_worker_releases_source_on_stop():
    source = FakeSource()
    mailbox = LatestFrameBuffer()
    worker = CaptureWorker(source_factory=lambda: source, output=mailbox)
    worker.start()
    assert source.started.wait(timeout=1.0)
    worker.stop(timeout=1.0)
    assert source.closed is True
    assert worker.is_alive() is False


def test_frame_source_stop_event_interrupts_reconnect_wait(monkeypatch):
    stop = threading.Event()
    source = OpenCvFrameSource("0", reconnect_delay_seconds=30.0)
    monkeypatch.setattr(source, "_open", lambda: (_ for _ in ()).throw(RuntimeError("offline")))
    thread = threading.Thread(target=lambda: list(source.frames(stop_event=stop)))
    thread.start()
    stop.set()
    thread.join(timeout=1.0)
    assert thread.is_alive() is False


def test_inference_worker_emits_error_without_dying_silently():
    mailbox = LatestFrameBuffer()
    results = ResultMailbox()
    worker = InferenceWorker(mailbox, results, evaluator=FailingEvaluator(RuntimeError("boom")))
    worker.start()
    mailbox.put(FramePacket(1, np.zeros((2, 2, 3), np.uint8), 1.0))
    event = results.take(timeout=1.0)
    worker.stop(timeout=1.0)
    assert isinstance(event, WorkerError)
    assert event.exception_type == "RuntimeError"


def test_inference_commands_apply_between_frames_and_embeddings_stay_internal():
    evaluator = FakeEvaluator()
    mailbox = LatestFrameBuffer()
    results = ResultMailbox()
    worker = InferenceWorker(mailbox, results, evaluator=evaluator)
    worker.start()
    worker.submit(SetEnrollmentMode(enabled=True))
    worker.submit(SetRecognitionConfig(config=recognition_config()))
    mailbox.put(FramePacket(1, np.zeros((2, 2, 3), np.uint8), 1.0))
    packet = results.take(timeout=1.0)
    worker.stop(timeout=1.0)
    assert evaluator.applied_configs == [recognition_config()]
    assert set(packet.enrollment_embeddings) == {1}


def test_capture_error_redacts_rtsp_credentials():
    source = FailingSource("rtsp://user:pass@camera.local/live?token=secret")
    mailbox = LatestFrameBuffer()
    results = ResultMailbox()
    worker = CaptureWorker(source_factory=lambda: source, output=mailbox, events=results)
    worker.start()
    error = results.take(timeout=1.0)
    worker.stop(timeout=1.0)
    assert "user" not in error.message
    assert "pass" not in error.message
    assert "token" not in error.message
```

- [ ] **Step 2: Run tests and observe missing workers**

```bash
.venv/bin/pytest tests/test_app_workers.py -q
```

Expected: import failure for `app.workers`.

- [ ] **Step 3: Implement capacity-one mailboxes**

Use a `threading.Condition` and the following semantics:

```python
@dataclass(slots=True)
class FramePacket:
    frame_id: int
    image: np.ndarray
    captured_monotonic: float


def put(self, packet: FramePacket) -> None:
    with self._condition:
        if self._closed:
            return
        if self._packet is not None:
            self._dropped += 1
        self._packet = packet
        self._condition.notify()

def take(self, timeout: float) -> FramePacket | None:
    deadline = time.monotonic() + timeout
    with self._condition:
        while self._packet is None and not self._closed:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                return None
            self._condition.wait(remaining)
        packet, self._packet = self._packet, None
        return packet
```

Use a separate `ResultMailbox` with one replaceable preview slot, a `queue.Queue(maxsize=64)` for `WorkerError`/lifecycle events, and one dedicated terminal-error slot. Preview publication never blocks and increments a replaced-result counter. Control/error publication uses a bounded timeout; on overflow it stores `WorkerError("ResultMailboxOverflow", ...)` in the terminal slot and stops the producer. Polling always drains the terminal slot first, so overflow is never silent.

- [ ] **Step 4: Implement stoppable workers**

Define the internal packet and commands:

```python
@dataclass(slots=True)
class ResultPacket:
    frame: FramePacket
    evaluation: FrameEvaluation
    enrollment_embeddings: dict[int, np.ndarray]


@dataclass(frozen=True, slots=True)
class WorkerError:
    worker: str
    exception_type: str
    message: str


@dataclass(frozen=True, slots=True)
class SetEnrollmentMode:
    enabled: bool


@dataclass(frozen=True, slots=True)
class SetRecognitionConfig:
    config: RecognitionConfig


InferenceCommand = SetEnrollmentMode | SetRecognitionConfig
```

`ResultPacket` never crosses into a report or UI widget. The controller consumes and clears `enrollment_embeddings`, then emits a public UI event containing only the rendered frame and `FrameEvaluation`.

`CaptureWorker` owns the `OpenCvFrameSource`, assigns monotonic frame IDs, and closes the source in `finally`. `InferenceWorker` blocks on `take(timeout=0.1)`, drains a thread-safe command queue before processing the next frame, invokes the evaluator, and sends structured errors.

For enrollment mode, the evaluator collects embeddings through Task 3's sink:

```python
class PipelineEvaluator:
    def __init__(self, pipeline: RecognitionPipeline) -> None:
        self.pipeline = pipeline

    def apply_recognition_config(self, config: RecognitionConfig) -> None:
        self.pipeline.apply_recognition_config(config)

    def evaluate(self, packet: FramePacket, *, collect_embeddings: bool) -> ResultPacket:
        embeddings: dict[int, np.ndarray] = {}

        def collect(track_id: int, vector: np.ndarray) -> None:
            if collect_embeddings:
                embeddings[track_id] = vector.copy()

        evaluation = self.pipeline.evaluate(
            packet.image,
            frame_id=packet.frame_id,
            captured_monotonic=packet.captured_monotonic,
            embedding_sink=collect if collect_embeddings else None,
        )
        return ResultPacket(packet, evaluation, embeddings)
```

`SetRecognitionConfig` invokes `pipeline.apply_recognition_config()` on the inference thread; `SetEnrollmentMode` changes only the worker's collection flag. Both workers use non-daemon threads. Inference stop closes its input mailbox:

```python
def stop(self, *, timeout: float) -> None:  # InferenceWorker
    self._stop_event.set()
    self._input.close()
    self.join(timeout)
    if self.is_alive():
        raise TimeoutError(f"{self.name} did not stop within {timeout:.1f}s")
```

Capture stop sets its event, closes the currently owned source under a lock to interrupt reads where the OpenCV backend permits it, then performs the same bounded join. Its run loop checks the event before publishing every frame and closes the source again in `finally`.

Change the core source signature to `frames(self, *, stop_event: threading.Event | None = None)`. Replace reconnect `time.sleep()` calls with:

```python
if stop_event is None:
    time.sleep(self.reconnect_delay_seconds)
elif stop_event.wait(self.reconnect_delay_seconds):
    return
```

Check `stop_event.is_set()` at the top of the frame loop. CLI callers that omit the argument retain existing behavior.

Capture must not call Tk, save pixels, or print RTSP credentials. Before creating `WorkerError`, replace the exact raw source string in exception text with `app.redaction.sanitize_source(str(source.source))` and truncate the message to 2000 characters.

- [ ] **Step 5: Verify worker teardown and commit**

```bash
.venv/bin/pytest tests/test_app_workers.py tests/test_config_camera.py -q
git add src/face_access/camera.py app/workers.py tests/test_app_workers.py tests/test_config_camera.py
git commit -m "feat: add latest-frame capture workers"
```

---

### Task 7: Add Numeric Metrics, Comparison, and Explicit Atomic Exports

**Files:**
- Create: `app/metrics.py`
- Create: `app/reporting.py`
- Create: `tests/test_app_metrics_reporting.py`

**Interfaces:**
- Produces: `PerformanceSnapshot`, `SessionSnapshot`, `RollingRate.mark(monotonic_time) -> float`, `SessionMetrics.observe(...)`, `SessionMetrics.snapshot(*, include_records: bool = False) -> SessionSnapshot`, `SessionMetrics.close()`.
- Produces: `compare_tuning(records, baseline, current) -> TuningComparison`.
- Produces: `export_json`, `export_csv`, `export_suggested_yaml`, and `export_png`.

- [ ] **Step 1: Write retention, redaction, and export tests**

```python
def test_metrics_spool_contains_numbers_but_no_pixels_or_embeddings(tmp_path, frame_evaluation):
    metrics = SessionMetrics(spool_dir=tmp_path, max_memory_records=2)
    metrics.observe(frame_evaluation, capture_fps=20.0, render_fps=18.0, dropped=3)
    snapshot = metrics.snapshot()
    text = metrics.spool_path.read_text(encoding="utf-8")
    assert snapshot.frame_count == 1
    assert "embedding" not in text
    assert "image" not in text
    metrics.close()
    assert metrics.spool_path.exists() is False


def test_rolling_rate_and_latency_are_measured_from_timestamps():
    rate = RollingRate(window_size=4)
    assert rate.mark(1.0) == 0.0
    assert rate.mark(1.05) == pytest.approx(20.0)
    assert rate.mark(1.10) == pytest.approx(20.0)


def test_report_redacts_rtsp_credentials_and_does_not_modify_config(tmp_path, report_snapshot):
    config = tmp_path / "config.yaml"
    config.write_text("sentinel: true\n", encoding="utf-8")
    destination = tmp_path / "qa.json"
    export_json(destination, report_snapshot, source="rtsp://user:pass@camera.local/live?token=secret")
    payload = destination.read_text(encoding="utf-8")
    assert "user" not in payload
    assert "pass" not in payload
    assert "token" not in payload
    assert config.read_text(encoding="utf-8") == "sentinel: true\n"


def test_png_is_written_only_by_explicit_function(tmp_path):
    image = np.zeros((4, 4, 3), dtype=np.uint8)
    assert list(tmp_path.iterdir()) == []
    export_png(tmp_path / "snapshot.png", image)
    assert (tmp_path / "snapshot.png").is_file()


def test_stale_cleanup_removes_only_owned_app_spools(tmp_path):
    stale = tmp_path / "face-qa-old.jsonl"
    unrelated = tmp_path / "other.jsonl"
    stale.write_text("{}\n", encoding="utf-8")
    unrelated.write_text("{}\n", encoding="utf-8")
    os.utime(stale, (1.0, 1.0))
    cleanup_stale_spools(tmp_path, now_epoch=100_000.0, max_age_seconds=86_400.0)
    assert stale.exists() is False
    assert unrelated.exists() is True
```

Add:

```python
def test_csv_and_suggested_yaml_have_stable_schemas(tmp_path, report_snapshot, tuning):
    csv_path = tmp_path / "qa.csv"
    yaml_path = tmp_path / "suggested.yaml"
    export_csv(csv_path, report_snapshot)
    export_suggested_yaml(yaml_path, tuning, report_snapshot)
    rows = list(csv.DictReader(csv_path.open(encoding="utf-8")))
    assert rows[0]["schema_version"] == "face-qa-summary/v1"
    proposal = yaml.safe_load(yaml_path.read_text(encoding="utf-8"))
    assert proposal["schema_version"] == "face-qa-suggested-config/v1"
    assert set(proposal["recognition"]) == {
        "cosine_threshold", "second_best_margin", "min_face_size",
        "blur_variance_threshold", "max_abs_yaw", "max_abs_pitch",
        "max_abs_roll", "temporal_window", "temporal_hits",
    }
    assert "database" not in proposal
    assert "security" not in proposal
```

- [ ] **Step 2: Run focused tests**

```bash
.venv/bin/pytest tests/test_app_metrics_reporting.py -q
```

Expected: missing module imports.

- [ ] **Step 3: Implement numeric-only session metrics**

Define:

```python
@dataclass(frozen=True, slots=True)
class PerformanceSnapshot:
    capture_fps: float
    inference_fps: float
    render_fps: float
    inference_latency_ms: float
    end_to_end_latency_ms: float
    dropped_frames: int
    actual_width: int
    actual_height: int


@dataclass(frozen=True, slots=True)
class SessionSnapshot:
    session_id: str
    frame_count: int
    face_count: int
    performance: PerformanceSnapshot
    records: tuple[dict[str, object], ...]
```

The default snapshot leaves `records=()` for frequent UI polling. An explicit report export calls `snapshot(include_records=True)`, flushes the spool, reads numeric JSONL records, and includes them in the immutable snapshot.

Create private spool files with mode `0600`:

```python
fd, raw_path = tempfile.mkstemp(prefix="face-qa-", suffix=".jsonl", dir=spool_dir)
os.chmod(raw_path, 0o600)
self._spool_file = os.fdopen(fd, "w", encoding="utf-8")
self.spool_path = Path(raw_path)
```

Convert `FrameEvaluation` to dictionaries containing frame ID, dimensions, timestamps, latency, drop counters, pose, quality values, match scores, consensus, and liveness only. Keep a bounded `deque(maxlen=max_memory_records)` and write every numeric record as one JSON line. `close()` closes and unlinks only its own exact spool path.

`RollingRate` stores a bounded deque of monotonic timestamps and returns `(len(samples) - 1) / (last - first)` when at least two distinct timestamps exist. The controller maintains separate capture, inference-completion, and render-poll meters. End-to-end latency is `render_monotonic - captured_monotonic`; inference latency comes from `FrameEvaluation.timings.total_seconds`. Actual resolution is read from each frame, never assumed from the requested source settings.

`cleanup_stale_spools()` considers only regular non-symlink files matching `face-qa-*.jsonl`, requires `path.stat().st_uid == os.getuid()`, and unlinks only files older than 24 hours. The controller invokes it once at startup on `Path(tempfile.gettempdir())`.

Implement comparison classification using stored numeric values:

```python
quality_pass = (
    record.face_size >= tuning.min_face_size
    and record.blur_variance >= tuning.blur_variance_threshold
    and abs(record.yaw_deg) <= tuning.max_abs_yaw
    and abs(record.pitch_deg) <= tuning.max_abs_pitch
    and abs(record.roll_deg) <= tuning.max_abs_roll
    and record.crop_valid
)
match_pass = (
    quality_pass
    and record.best_score is not None
    and record.best_score >= tuning.cosine_threshold
    and record.score_margin >= tuning.second_best_margin
)
```

Report `comparable_face_count` so the UI never implies a comparison for faces without recognition scores.

- [ ] **Step 4: Implement redacted atomic exports**

Use:

```python
def _atomic_write(path: Path, writer: Callable[[IO[Any]], None], *, binary: bool) -> None:
    destination = path.expanduser().resolve()
    destination.parent.mkdir(parents=True, exist_ok=True)
    mode = "wb" if binary else "w"
    kwargs = {} if binary else {"encoding": "utf-8", "newline": ""}
    with tempfile.NamedTemporaryFile(mode=mode, dir=destination.parent, delete=False, **kwargs) as handle:
        temp_path = Path(handle.name)
        writer(handle)
        handle.flush()
        os.fsync(handle.fileno())
    try:
        os.replace(temp_path, destination)
    except BaseException:
        temp_path.unlink(missing_ok=True)
        raise
```

Sanitize every source through `app.redaction.sanitize_source`. JSON uses schema `face-qa-report/v1`; CSV starts with `schema_version=face-qa-summary/v1`; proposed YAML uses `face-qa-suggested-config/v1` and only a `recognition` override mapping plus sanitized metadata.

Use this stable CSV column order:

```python
CSV_COLUMNS = (
    "schema_version", "session_id", "source", "started_at", "ended_at",
    "frame_count", "face_count", "track_id", "identity_outcome",
    "quality_pass_rate", "latency_mean_ms", "latency_p95_ms",
    "capture_fps_mean", "inference_fps_mean", "render_fps_mean",
    "dropped_frames", "yaw_mean", "pitch_mean", "roll_mean",
    "blur_mean", "match_rate", "ambiguity_rate", "score_mean",
    "margin_mean", "liveness_pass_count", "consensus_pass_count",
    "attendance_mode", "attendance_written", "attendance_cooldown_skipped",
    "attendance_failed",
)
```

JSON contains sanitized session/source metadata, diagnostics, baseline/current tuning, aggregates, per-frame numeric observations, enrollment numeric summary, attendance outcomes, and errors. Serialize datetimes as UTC ISO-8601 and enums by `.value`.

`export_png()` receives an already-rendered BGR frame and calls `_atomic_write()` with `cv2.imencode(".png", image)[1].tobytes()`. No timer or worker invokes it.

- [ ] **Step 5: Verify and commit**

```bash
.venv/bin/pytest tests/test_app_metrics_reporting.py -q
git add app/metrics.py app/reporting.py tests/test_app_metrics_reporting.py
git commit -m "feat: add numeric QA metrics and explicit exports"
```

---

### Task 8: Implement the Guided Eight-Sample Enrollment Session

**Files:**
- Create: `app/enrollment.py`
- Create: `tests/test_app_enrollment.py`

**Interfaces:**
- Consumes: `FaceEvaluation`, raw frame, `SFaceRecognizer.extract`, and `FaceRepository.enroll_templates`.
- Produces: `EnrollmentSession.consider(...) -> EnrollmentProgress` and `EnrollmentSession.save(...) -> EnrollmentCommit`.

- [ ] **Step 1: Write exact quota and rejection tests**

```python
EXPECTED_SLOTS = (
    "front_1", "front_2", "left_1", "left_2",
    "right_1", "right_2", "near_1", "far_1",
)


def test_enrollment_accepts_only_requested_pose_and_eight_slots(valid_face):
    session = EnrollmentSession(min_interval_seconds=0.5)
    observations = [
        (1, 0.0, 100.0), (2, 2.0, 102.0),
        (3, -25.0, 101.0), (4, -28.0, 100.0),
        (5, 25.0, 101.0), (6, 28.0, 100.0),
        (7, 0.0, 116.0), (8, 0.0, 86.0),
    ]
    for index, (frame_id, yaw, face_size) in enumerate(observations):
        progress = session.consider(
            frame_id=frame_id,
            observed_monotonic=index * 0.6,
            face=replace(valid_face, pose_deg=(yaw, 0.0, 0.0), quality=quality(face_size)),
            embedding=np.eye(8, dtype=np.float32)[index],
        )
        assert progress.accepted_count == index + 1
    assert progress.completed is True
    assert progress.accepted_slots == EXPECTED_SLOTS


def test_enrollment_rejects_blur_duplicate_frame_and_early_save(valid_face, repository):
    session = EnrollmentSession(min_interval_seconds=0.5)
    rejected = session.consider(
        frame_id=1,
        observed_monotonic=0.0,
        face=replace(valid_face, quality=failed_quality("face_too_blurry")),
        embedding=np.array([1.0, 0.0]),
    )
    assert rejected.reason == "face_too_blurry"
    with pytest.raises(RuntimeError, match="requires 8 accepted samples"):
        session.save(repository=repository, model_name="sface", model_version="2021dec")
```

Add:

```python
def test_near_and_far_use_front_size_baseline(completed_through_right, valid_face):
    session = completed_through_right
    wrong_near = session.consider(
        frame_id=7,
        observed_monotonic=4.0,
        face=replace(valid_face, quality=quality(105.0)),
        embedding=np.array([1.0, 0.0], dtype=np.float32),
    )
    assert wrong_near.accepted is False
    assert wrong_near.reason == "move_slightly_nearer"


def test_cancel_zeroizes_staged_embeddings(valid_face):
    session = EnrollmentSession(min_interval_seconds=0.5)
    vector = np.array([1.0, 0.0], dtype=np.float32)
    session.consider(
        frame_id=1,
        observed_monotonic=0.0,
        face=valid_face,
        embedding=vector,
    )
    staged = session._embeddings[0]
    session.cancel()
    assert np.count_nonzero(staged) == 0
    assert session.accepted_count == 0


def test_save_calls_repository_once(complete_session, repository):
    result = complete_session.save(
        repository=repository,
        model_name="sface",
        model_version="2021dec",
    )
    assert repository.enroll_calls == 1
    assert len(result.template_ids) == 8
```

Multiple-face/no-face rejection is tested at the controller boundary in Task 9 because only the controller receives complete frame results.

- [ ] **Step 2: Run focused tests**

```bash
.venv/bin/pytest tests/test_app_enrollment.py -q
```

Expected: import failure for `app.enrollment`.

- [ ] **Step 3: Implement deterministic slots and guidance**

Use:

```python
SLOTS = (
    PoseSlot("front_1", "Nhìn chính diện", "front"),
    PoseSlot("front_2", "Giữ chính diện và thay đổi nhẹ", "front"),
    PoseSlot("left_1", "Quay mặt sang trái", "left"),
    PoseSlot("left_2", "Giữ hướng trái và thay đổi nhẹ", "left"),
    PoseSlot("right_1", "Quay mặt sang phải", "right"),
    PoseSlot("right_2", "Giữ hướng phải và thay đổi nhẹ", "right"),
    PoseSlot("near_1", "Tiến lại gần nhẹ", "near"),
    PoseSlot("far_1", "Lùi ra xa nhẹ", "far"),
)
```

Acceptance predicates:

```python
if kind == "front":
    return abs(yaw) <= 12.0
if kind == "left":
    return yaw <= -20.0
if kind == "right":
    return yaw >= 20.0
front_size = statistics.fmean(self._front_face_sizes)
if kind == "near":
    return abs(yaw) <= 12.0 and face_size >= front_size * 1.12
if kind == "far":
    return abs(yaw) <= 12.0 and face_size <= front_size * 0.88
raise ValueError(f"unsupported pose kind: {kind}")
```

Reject when quality fails, frame ID repeats, acceptance interval is under `0.5` seconds, pose is wrong, or embedding is non-finite/zero. Store normalized copies in memory only.

- [ ] **Step 4: Save only after explicit completion**

`save()` calls:

```python
commit = repository.enroll_templates(
    person_id=self.person_id,
    employee_code=self.employee_code,
    display_name=self.display_name,
    embeddings=tuple(self._embeddings),
    model_name=model_name,
    model_version=model_version,
)
self.cancel()
return commit
```

`cancel()` overwrites each NumPy array with zeros before clearing lists and sets state to cancelled. No frame or crop is retained.

- [ ] **Step 5: Verify and commit**

```bash
.venv/bin/pytest tests/test_app_enrollment.py tests/test_repository_enrollment.py -q
git add app/enrollment.py tests/test_app_enrollment.py
git commit -m "feat: add guided eight-sample enrollment"
```

---

### Task 9: Add Explicit Attendance Gate and Application Controller

**Files:**
- Create: `app/attendance.py`
- Create: `app/controller.py`
- Create: `tests/test_app_attendance_controller.py`

**Interfaces:**
- Consumes: config path, diagnostics resources, workers, metrics, reporting, enrollment, and `AttendanceCandidate`.
- Produces: `AttendanceService.handle(candidate) -> AttendanceOutcome`.
- Produces: `AppController.start_diagnostics`, `start_source`, `stop_source`, `set_attendance_enabled`, `begin_enrollment`, `cancel_enrollment`, `save_enrollment`, `update_tuning`, `poll_events`, `shutdown`, and export methods.

- [ ] **Step 1: Write dry-run, write, failure, and state tests**

```python
def test_attendance_is_dry_run_by_default_and_does_not_consume_write_cooldown(repository, candidate):
    service = AttendanceService(
        repository,
        cooldown_seconds=60,
        camera_id="cam-1",
        calibrated=False,
        error_sanitizer=lambda error: str(error),
    )
    dry = service.handle(candidate)
    assert dry.mode == "dry_run"
    assert repository.events == []
    service.set_enabled(True)
    written = service.handle(candidate)
    assert written.mode == "written"
    assert written.decision == "matched_test"
    assert len(repository.events) == 1


def test_failed_write_disables_attendance_but_live_state_remains(repository, candidate):
    repository.record_event_error = RuntimeError("database down")
    service = AttendanceService(
        repository,
        cooldown_seconds=60,
        camera_id="cam-1",
        calibrated=True,
        error_sanitizer=lambda error: str(error),
    )
    service.set_enabled(True)
    result = service.handle(candidate)
    assert result.mode == "write_failed"
    assert service.enabled is False
    assert service.available is False


def test_controller_rejects_invalid_transitions():
    controller = ready_controller()
    assert controller.state is AppState.IDLE
    with pytest.raises(InvalidTransition):
        controller.save_enrollment()
    controller.start_source(SourceSpec("0", "cam-1"))
    assert controller.state is AppState.LIVE_DRY_RUN
    controller.set_attendance_enabled(True)
    assert controller.state is AppState.LIVE_RECORDING
    controller.begin_enrollment(person_id="p1")
    assert controller.state is AppState.ENROLLING
    assert controller.attendance.enabled is False
```

Add:

```python
def test_toggle_and_camera_change_do_not_reset_write_cooldown(repository, candidate):
    service = ready_attendance_service(repository)
    service.set_enabled(True)
    first = service.handle(candidate)
    service.set_enabled(False)
    service.camera_id = "cam-2"
    service.set_enabled(True)
    second = service.handle(replace(
        candidate,
        occurred_at=candidate.occurred_at + timedelta(seconds=1),
    ))
    assert first.mode == "written"
    assert second.mode == "cooldown"
    assert len(repository.events) == 1


def test_tuning_does_not_mutate_baseline_or_config_file(ready_controller, tmp_path):
    config_path = ready_controller.config_path
    before_bytes = config_path.read_bytes()
    before_config = ready_controller.resources.config
    updated = replace(ready_controller.current_tuning, cosine_threshold=0.5)
    ready_controller.update_tuning(updated)
    assert ready_controller.resources.config == before_config
    assert config_path.read_bytes() == before_bytes


def test_diagnostics_start_is_nonblocking(tmp_path):
    entered = threading.Event()
    release = threading.Event()

    def slow_diagnostics(path):
        entered.set()
        assert release.wait(timeout=1.0)
        return ready_resources()

    controller = AppController(
        config_path=tmp_path / "config.yaml",
        diagnostic_runner=slow_diagnostics,
    )
    controller.start_diagnostics()
    assert entered.wait(timeout=0.2)
    assert controller.resources is None
    release.set()
    wait_until(lambda: bool(controller.poll_events()), timeout=1.0)
    assert controller.resources is not None
    assert controller.state is AppState.IDLE


def test_enrollment_rejects_zero_or_multiple_faces(ready_controller, result_packet):
    ready_controller.begin_enrollment(person_id="p1")
    ready_controller._consume_result(replace(
        result_packet,
        evaluation=replace(result_packet.evaluation, faces=()),
        enrollment_embeddings={},
    ))
    assert ready_controller.enrollment.accepted_count == 0
    two_faces = result_packet.evaluation.faces * 2
    ready_controller._consume_result(replace(
        result_packet,
        evaluation=replace(result_packet.evaluation, faces=two_faces),
        enrollment_embeddings={1: np.ones(2), 2: np.ones(2)},
    ))
    assert ready_controller.enrollment.accepted_count == 0
```

- [ ] **Step 2: Run focused tests**

```bash
.venv/bin/pytest tests/test_app_attendance_controller.py -q
```

Expected: missing module imports.

- [ ] **Step 3: Implement attendance service**

Use two independent cooldowns:

```python
@dataclass(frozen=True, slots=True)
class AttendanceOutcome:
    mode: str
    eligible: bool
    event_id: str | None
    decision: str
    error: str | None


def __init__(
    self,
    repository: FaceRepository | None,
    *,
    cooldown_seconds: int,
    camera_id: str,
    calibrated: bool,
    error_sanitizer: Callable[[object], str],
) -> None:
    self.repository = repository
    self.available = repository is not None
    self.enabled = False
    self.camera_id = camera_id
    self.calibrated = calibrated
    self._error_sanitizer = error_sanitizer
    self.last_error: str | None = None
    self._dry_cooldown = AttendanceCooldown(seconds=cooldown_seconds)
    self._write_cooldown = AttendanceCooldown(seconds=cooldown_seconds)
```

```python
def handle(self, candidate: AttendanceCandidate) -> AttendanceOutcome:
    if not self.enabled:
        eligible = self._dry_cooldown.should_record(
            candidate.person_id, candidate.event_type, candidate.occurred_at
        )
        return AttendanceOutcome("dry_run", eligible, None, candidate.decision, None)
    if not self.available:
        return AttendanceOutcome("unavailable", False, None, candidate.decision, self.last_error)
    if not self._write_cooldown.is_eligible(
        candidate.person_id, candidate.event_type, candidate.occurred_at
    ):
        return AttendanceOutcome("cooldown", False, None, candidate.decision, None)
    decision = "authorized_attendance" if self.calibrated else "matched_test"
    try:
        assert self.repository is not None
        event_id = self.repository.record_event(
            person_id=candidate.person_id,
            camera_id=self.camera_id,
            event_type=candidate.event_type,
            decision=decision,
            score=candidate.score,
            liveness=candidate.liveness,
            reason=candidate.reason,
            occurred_at=candidate.occurred_at,
        )
    except Exception as exc:
        self.enabled = False
        self.available = False
        self.last_error = self._error_sanitizer(exc)
        return AttendanceOutcome("write_failed", False, None, decision, self.last_error)
    self._write_cooldown.mark_recorded(
        candidate.person_id, candidate.event_type, candidate.occurred_at
    )
    return AttendanceOutcome("written", True, event_id, decision, None)
```

`set_enabled(True)` raises `RuntimeError("attendance repository unavailable")` when `available` is false. `set_enabled(False)` always succeeds. A write exception leaves the service unavailable until the operator explicitly retries diagnostics. `rebind_repository(repository)` restores availability without replacing `_write_cooldown` or `_dry_cooldown`, so diagnostic retry cannot bypass cooldown.

Never expose Face Assertion enablement or relay controls in the dashboard.

- [ ] **Step 4: Implement controller transitions and orchestration**

Use an injectable constructor for deterministic tests:

```python
def __init__(
    self,
    *,
    config_path: Path,
    default_width: int = 640,
    default_height: int = 480,
    diagnostic_runner: Callable[[Path], RuntimeResources] = run_diagnostics,
    source_factory: Callable[[SourceSpec], OpenCvFrameSource] | None = None,
) -> None:
    self.config_path = config_path
    self.default_width = default_width
    self.default_height = default_height
    self._diagnostic_runner = diagnostic_runner
    self._source_factory = source_factory or self._default_source_factory
    self.state = AppState.DIAGNOSTIC_ONLY
    self.resources: RuntimeResources | None = None
```

Tests use a diagnostic runner returning `ready_resources()` and a fake source factory; production uses the defaults.

Create a transition table:

```python
ALLOWED = {
    AppState.IDLE: {AppState.STARTING, AppState.DIAGNOSTIC_ONLY, AppState.ENROLLING},
    AppState.STARTING: {AppState.LIVE_DRY_RUN, AppState.ERROR, AppState.STOPPING},
    AppState.LIVE_DRY_RUN: {AppState.LIVE_RECORDING, AppState.ENROLLING, AppState.STOPPING, AppState.ERROR},
    AppState.LIVE_RECORDING: {AppState.LIVE_DRY_RUN, AppState.ENROLLING, AppState.STOPPING, AppState.ERROR},
    AppState.ENROLLING: {AppState.LIVE_DRY_RUN, AppState.IDLE, AppState.ERROR},
    AppState.STOPPING: {AppState.IDLE, AppState.DIAGNOSTIC_ONLY, AppState.ERROR},
    AppState.DIAGNOSTIC_ONLY: {AppState.STARTING, AppState.IDLE},
    AppState.ERROR: {AppState.IDLE, AppState.DIAGNOSTIC_ONLY, AppState.STARTING},
}
```

`start_source()` constructs `OpenCvFrameSource` with the `SourceSpec` dimensions; UI-created specs use the controller defaults of 640×480 unless the operator launched with explicit `--width/--height` overrides. When an analyzer exists, construct `RecognitionPipeline` with the optional recognizer/repository so database or SFace failure still permits geometry QA. When no analyzer exists, use an evaluator that returns an empty warning-bearing `FrameEvaluation` for raw preview. Before the first analyzed frame it reapplies the current recognition config on the inference worker so tracker, consensus, and liveness state are fresh. It updates the existing attendance service's camera ID without replacing its write cooldown. `poll_events()` drains result/control events and passes each preview to `_consume_result()`, which records numeric metrics, routes attendance/enrollment data, zeroizes internal embeddings, and returns a public raw-frame/evaluation UI event.

The preview event has no embedding field:

```python
UiEvent(
    kind="preview",
    payload={
        "frame_bgr": packet.frame.image,
        "evaluation": packet.evaluation,
        "performance": self.metrics.snapshot().performance,
    },
)
```

`start_diagnostics()` runs the injected `run_diagnostics(config_path)` callable on a non-daemon background thread and posts `DiagnosticsCompleted` or `DiagnosticsFailed` to the control mailbox. The Tk window is constructed before this method is called. The controller starts in `DIAGNOSTIC_ONLY` with only source/safe-export controls until the result arrives.

The controller retains `RuntimeResources` privately and emits only `resources.report` in the diagnostics `UiEvent`; analyzer, recognizer, repository, key material, and database objects never enter UI payloads.

`update_tuning()` validates and stores a new immutable `SessionTuning`, converts it without mutating the loaded config:

```python
recognition = replace(
    self.resources.config.recognition,
    cosine_threshold=tuning.cosine_threshold,
    second_best_margin=tuning.second_best_margin,
    min_face_size=tuning.min_face_size,
    blur_variance_threshold=tuning.blur_variance_threshold,
    max_abs_yaw=tuning.max_abs_yaw,
    max_abs_pitch=tuning.max_abs_pitch,
    max_abs_roll=tuning.max_abs_roll,
    temporal_window=tuning.temporal_window,
    temporal_hits=tuning.temporal_hits,
)
self.inference_worker.submit(SetRecognitionConfig(recognition))
```

The command is processed between frames. This method never calls `load_config()` or writes a path.

Entering enrollment:

```python
self.attendance.set_enabled(False)
self._transition(AppState.ENROLLING)
self.inference_worker.submit(SetEnrollmentMode(enabled=True))
self.enrollment = EnrollmentSession(
    person_id=person_id,
    employee_code=employee_code,
    display_name=display_name,
    min_interval_seconds=0.5,
)
```

While enrolling, `poll_events()` requires exactly one `FaceEvaluation`, pops the matching NumPy vector from `ResultPacket.enrollment_embeddings`, calls `EnrollmentSession.consider()`, overwrites that vector with zeros in `finally`, and clears the result dictionary. Outside enrollment it clears and zeroizes any unexpected internal embedding immediately. `cancel_enrollment()` and successful save submit `SetEnrollmentMode(enabled=False)`.

Attendance candidates are passed to `AttendanceService.handle()` only in `LIVE_DRY_RUN` or `LIVE_RECORDING`. They are ignored in `ENROLLING`, `STOPPING`, `ERROR`, and `DIAGNOSTIC_ONLY`.

Controller export methods are the only route to `app.reporting` functions and require explicit destination arguments from UI dialogs. Every export rejects a destination whose resolved path equals the loaded `config_path`; proposed configuration must be written to a different operator-selected filename.

```python
def _validate_export_destination(self, destination: Path) -> Path:
    resolved = destination.expanduser().resolve()
    if resolved == self.config_path.expanduser().resolve():
        raise ValueError("exports must not overwrite config.yaml")
    return resolved
```

- [ ] **Step 5: Verify and commit**

```bash
.venv/bin/pytest tests/test_app_attendance_controller.py tests/test_app_workers.py tests/test_app_enrollment.py -q
git add app/attendance.py app/controller.py tests/test_app_attendance_controller.py
git commit -m "feat: orchestrate safe attendance and app state"
```

---

### Task 10: Build Overlay Rendering and the B+ CustomTkinter Dashboard

**Files:**
- Create: `app/ui/__init__.py`
- Create: `app/ui/live_view.py`
- Create: `app/ui/inspector.py`
- Create: `app/ui/diagnostics.py`
- Create: `app/ui/enrollment.py`
- Create: `app/ui/dashboard.py`
- Create: `tests/test_app_ui_rendering.py`

**Interfaces:**
- Consumes: `AppController`, `FrameEvaluation`, diagnostics, tuning comparison, and enrollment progress.
- Produces: `render_overlay(frame_bgr, evaluation, options) -> np.ndarray`.
- Produces: `Dashboard(controller)` with a main-thread `after(33, poll)` loop.

- [ ] **Step 1: Write headless overlay and import tests**

```python
def test_overlay_draws_box_landmarks_and_pose_without_mutating_source(frame, evaluation):
    original = frame.copy()
    rendered = render_overlay(
        frame,
        evaluation,
        OverlayOptions(box=True, landmarks=True, pose=True, quality=True, recognition=True, liveness=True),
    )
    np.testing.assert_array_equal(frame, original)
    assert rendered.shape == frame.shape
    assert np.count_nonzero(rendered != original) > 0


def test_ui_modules_import_without_constructing_tk_root():
    import app.ui.dashboard
    import app.ui.diagnostics
    import app.ui.enrollment
    import app.ui.inspector
    import app.ui.live_view
```

Do not instantiate `CTk()` in pytest because the execution environment has no `$DISPLAY`.

- [ ] **Step 2: Run focused UI tests**

```bash
.venv/bin/pytest tests/test_app_ui_rendering.py -q
```

Expected: missing UI module imports.

- [ ] **Step 3: Implement pure overlay rendering**

Invoke the user-requested `redesign-existing-projects` skill before editing UI files. Apply its hierarchy, density, typography, spacing, state, and accessibility audit to the approved B+ layout; do not replace the approved 70/30 camera/inspector structure or add decorative features outside the specification.

`render_overlay()` copies the input frame and, for each face:

```python
x1, y1, x2, y2 = face.box
color = (40, 200, 90) if face.match and face.match.matched else (40, 90, 230)
if options.box:
    cv2.rectangle(output, (x1, y1), (x2, y2), color, 2)
if options.landmarks:
    for x, y in face.landmarks:
        cv2.circle(output, (round(x), round(y)), 1, (0, 220, 255), -1, cv2.LINE_AA)
if options.pose:
    draw_pose_axes(output, face.box, face.pose_deg)
```

Implement pose axes without another model call:

```python
def draw_pose_axes(
    image: np.ndarray,
    box: tuple[int, int, int, int],
    pose_deg: tuple[float, float, float],
) -> None:
    yaw, pitch, roll = (math.radians(value) for value in pose_deg)
    x1, y1, x2, y2 = box
    origin = ((x1 + x2) // 2, (y1 + y2) // 2)
    size = max(20, int(min(x2 - x1, y2 - y1) * 0.35))
    x_axis = (
        int(origin[0] + size * (math.cos(yaw) * math.cos(roll))),
        int(origin[1] + size * (math.cos(pitch) * math.sin(roll))),
    )
    y_axis = (
        int(origin[0] + size * (-math.cos(yaw) * math.sin(roll))),
        int(origin[1] + size * (math.cos(pitch) * math.cos(roll))),
    )
    z_axis = (
        int(origin[0] + size * math.sin(yaw)),
        int(origin[1] - size * math.sin(pitch)),
    )
    cv2.line(image, origin, x_axis, (0, 0, 255), 2, cv2.LINE_AA)
    cv2.line(image, origin, y_axis, (0, 255, 0), 2, cv2.LINE_AA)
    cv2.line(image, origin, z_axis, (255, 0, 0), 2, cv2.LINE_AA)
```

Draw quality reason, best score/margin, consensus hits, and liveness prompt only when their option is enabled. Redact source credentials before any status text.

- [ ] **Step 4: Implement focused CustomTkinter panels**

`InspectorPanel` shows selected track, pose, face size, blur, each quality gate, recognition score/margin, consensus, liveness, baseline/current tuning controls, reset, compare, and proposed-config export.

Use these displayed control ranges: cosine `[-1.0, 1.0]` step `0.001`; identity margin `[0.0, 0.5]` step `0.001`; minimum face size `[32, 320]` step `1`; blur threshold `[0, 500]` step `1`; yaw/pitch/roll `[5, 90]` step `1`; temporal window `[1, 30]` step `1`; temporal hits `[1, temporal_window]` step `1`.

Use a concrete slider binding:

```python
def _on_cosine_changed(self, value: float) -> None:
    tuning = replace(self._current_tuning, cosine_threshold=round(float(value), 3))
    tuning.validate()
    self._current_tuning = tuning
    self._on_tuning_changed(tuning)
```

Debounce updates with `after_cancel()` and `after(150, ...)`. Enforce `temporal_hits <= temporal_window` before invoking the controller.

`DiagnosticsPanel` renders every check with status, message, copyable detail, and dependent capability. It contains no Run/Fix/Install/Build buttons.

`EnrollmentDialog` shows identity fields, the current Vietnamese pose guidance, eight slot indicators, quality rejection reason, progress `n/8`, Cancel, and a Save button enabled only when `completed` is true.

- [ ] **Step 5: Implement the 70/30 dashboard**

Use:

```python
class Dashboard(ctk.CTk):
    POLL_MS = 33

    def __init__(self, controller: AppController) -> None:
        super().__init__()
        self.controller = controller
        self.title("Secure Face Access — QA Dashboard")
        self.geometry("1440x900")
        self.minsize(1120, 720)
        self.grid_columnconfigure(0, weight=7)
        self.grid_columnconfigure(1, weight=3)
        self.grid_rowconfigure(1, weight=1)
        self._build_command_bar()
        self.live_view = LiveView(self)
        self.inspector = InspectorPanel(self, on_tuning_changed=controller.update_tuning)
        self.status_bar = StatusBar(self)
        self.protocol("WM_DELETE_WINDOW", self._on_close)
        self.after(self.POLL_MS, self._poll)

    def _poll(self) -> None:
        for event in self.controller.poll_events():
            self._apply_event(event)
        if not self._closing:
            self._poll_after_id = self.after(self.POLL_MS, self._poll)

    def _on_close(self) -> None:
        self._closing = True
        if self._poll_after_id is not None:
            self.after_cancel(self._poll_after_id)
        self.controller.shutdown(timeout=2.0)
        self.destroy()
```

The command bar contains source type/value, Start, Stop, status, `Ghi attendance`, Enrollment, `Chụp PNG`, `Xuất report JSON + CSV`, and proposed-config export. The report button asks for one base filename, then explicitly calls controller JSON and CSV exports as `<base>.json` and `<base>.csv`; it reports each output path and any partial failure. Every enabled state comes from controller state/capabilities. The attendance switch initializes off and displays a clear dry-run badge.

`LiveView.show()` converts the rendered BGR array to RGB, resizes with preserved aspect ratio, creates `ImageTk.PhotoImage` on the main thread, and retains one reference on the widget.

`StatusBar` shows requested and actual resolution, capture/inference/render FPS, inference and end-to-end latency, and replaced-frame count. It renders `Dưới mục tiêu 15 FPS` whenever measured render or inference FPS is nonzero and below `15.0`; it never reports the target as achieved without measured data.

File dialogs are opened only in direct button callbacks. `LiveView` retains one in-memory copy of the latest rendered BGR frame; the snapshot callback passes a copy to `controller.export_snapshot(destination, rendered_bgr)`. It writes nothing when no rendered frame exists or the dialog is cancelled.

Initialize `_closing = False` and `_poll_after_id = None` before scheduling. `controller.shutdown()` turns attendance off, cancels enrollment, stops workers with bounded joins, closes/unlinks the numeric spool, and releases the camera before Tk destruction.

- [ ] **Step 6: Verify headless imports/rendering and commit**

```bash
.venv/bin/pytest tests/test_app_ui_rendering.py -q
.venv/bin/python -m compileall -q app
git add app/ui tests/test_app_ui_rendering.py
git commit -m "feat: add CustomTkinter QA dashboard"
```

---

### Task 11: Add Entrypoint, Controller Integration, and Deterministic End-to-End Tests

**Files:**
- Create: `app/__main__.py`
- Create: `tests/test_app_integration.py`
- Modify: `README.md:31-72`
- Modify: `README.md:221-242`

**Interfaces:**
- Produces: `python -m app --config PATH`.
- Verifies all application services together without a physical display or camera.

- [ ] **Step 1: Write parser and integration tests**

```python
def test_entrypoint_defaults_to_config_yaml():
    args = build_parser().parse_args([])
    assert args.config == Path("config.yaml")
    assert args.width == 640
    assert args.height == 480


def test_fake_live_session_drops_stale_frames_and_dry_run_writes_nothing(app_harness):
    app_harness.start()
    app_harness.source.push_frames(20)
    app_harness.wait_for_result(timeout=2.0)
    assert app_harness.controller.state is AppState.LIVE_DRY_RUN
    assert app_harness.controller.metrics.snapshot().dropped_frames > 0
    assert app_harness.repository.list_events(limit=10) == []
    app_harness.stop()


def test_fake_live_session_records_only_after_toggle_and_cooldown(app_harness):
    app_harness.start()
    app_harness.controller.set_attendance_enabled(True)
    app_harness.source.push_consensus("p1", occurrences=6)
    app_harness.wait_for_attendance(timeout=2.0)
    events = app_harness.repository.list_events(limit=10)
    assert len(events) == 1
    assert events[0]["decision"] == "matched_test"
    app_harness.stop()
```

Add:

```python
def test_enrollment_and_manual_exports_preserve_media_and_config_policy(app_harness, tmp_path):
    before_config = app_harness.config_path.read_bytes()
    app_harness.start()
    app_harness.controller.begin_enrollment(
        employee_code="EMP-QA",
        display_name="QA User",
    )
    app_harness.source.push_guided_enrollment_frames()
    app_harness.wait_until_enrollment_complete(timeout=3.0)
    commit = app_harness.controller.save_enrollment()
    assert len(commit.template_ids) == 8
    assert len(app_harness.repository.list_active_templates()) == 8
    assert list(tmp_path.glob("*.png")) == []
    assert list(tmp_path.glob("*.jpg")) == []
    assert list(tmp_path.glob("*.mp4")) == []

    json_path = tmp_path / "qa.json"
    csv_path = tmp_path / "qa.csv"
    yaml_path = tmp_path / "suggested.yaml"
    png_path = tmp_path / "manual.png"
    app_harness.controller.export_json_report(json_path)
    app_harness.controller.export_csv_report(csv_path)
    app_harness.controller.export_suggested_config(yaml_path)
    app_harness.controller.export_snapshot(png_path, np.zeros((8, 8, 3), dtype=np.uint8))

    assert json.loads(json_path.read_text(encoding="utf-8"))["schema_version"] == "face-qa-report/v1"
    assert next(csv.DictReader(csv_path.open(encoding="utf-8")))["schema_version"] == "face-qa-summary/v1"
    assert yaml.safe_load(yaml_path.read_text(encoding="utf-8"))["schema_version"] == "face-qa-suggested-config/v1"
    assert png_path.is_file()
    assert app_harness.config_path.read_bytes() == before_config
    app_harness.stop()
```

- [ ] **Step 2: Run integration tests**

```bash
.venv/bin/pytest tests/test_app_integration.py -q
```

Expected: missing entrypoint/parser or controller wiring failures.

- [ ] **Step 3: Implement safe entrypoint**

Use:

```python
def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="python -m app")
    parser.add_argument("--config", type=Path, default=Path("config.yaml"))
    parser.add_argument("--width", type=int, default=640)
    parser.add_argument("--height", type=int, default=480)
    return parser


def main() -> int:
    args = build_parser().parse_args()
    ctk.set_appearance_mode("dark")
    ctk.set_default_color_theme("blue")
    controller = AppController(
        config_path=args.config,
        default_width=args.width,
        default_height=args.height,
    )
    dashboard = Dashboard(controller)
    controller.start_diagnostics()
    dashboard.mainloop()
    return 0
```

The `Dashboard` and its initial diagnostic-only controls are constructed before model/database checks begin. Diagnostics run in the controller's background thread and must complete without causing an unhandled exit; configuration failure becomes a rendered `DIAGNOSTIC_ONLY` report.

- [ ] **Step 4: Document terminal setup and safety behavior**

Add README commands:

```bash
./scripts/setup_env.sh
./scripts/bootstrap_3ddfa.sh
.venv/bin/face-access --config config.yaml validate-assets
.venv/bin/python -m app --config config.yaml
```

Document 640×480 defaults, ≥15 FPS target as best effort, webcam/RTSP selection, overlay controls, degraded diagnostics, no GUI build/install, dry-run attendance switch, `matched_test`, enrollment quotas, no automatic media retention, report formats, proposed YAML behavior, and exact desktop smoke steps from the design specification.

- [ ] **Step 5: Run all headless tests and commit**

```bash
.venv/bin/pytest -q
.venv/bin/python -m compileall -q src app
.venv/bin/python -c "import app.__main__, customtkinter, PIL.ImageTk"
git add app/__main__.py tests/test_app_integration.py README.md
git commit -m "feat: integrate local face QA application"
```

---

### Task 12: Review, Runtime Verification, and Requirement-by-Requirement Audit

**Files:**
- Modify only files required by evidence-backed review findings.
- Create: `docs/SYSTEM_AUDIT_2026-07-31.md`
- Create: `docs/QA_DASHBOARD_VALIDATION.md`

**Interfaces:**
- Consumes: the approved design specification and all implementation commits.
- Produces: a validation record that separates headless proof from real desktop/camera evidence.

- [ ] **Step 1: Run static and automated verification**

```bash
git status --short
git diff --check master...HEAD
.venv/bin/python -m compileall -q src app
.venv/bin/pytest -q
.venv/bin/face-access --config config.yaml validate-assets
git -C third_party/3DDFA_V2 remote get-url origin
git -C third_party/3DDFA_V2 rev-parse HEAD
git -C third_party/3DDFA_V2 status --short --branch
```

Expected: clean whitespace, successful compilation, all tests passing, and native/model validation passing after the terminal bootstrap repair.

Confirm integration use, not only clone presence:

```bash
rg -n "ThreeDdfaAdapter|three_ddfa\\.root|TDDFA_ONNX|FaceBoxes_ONNX" src/face_access config.example.yaml
```

Expected: `RecognitionPipeline` receives `ThreeDdfaAdapter`, runtime construction uses configured `third_party/3DDFA_V2`, and the adapter imports upstream ONNX modules.

- [ ] **Step 2: Run focused privacy/safety searches**

```bash
rg -n "imwrite|VideoWriter|pickle\\.dump|np\\.save|open\\(.+[\"']wb" app src/face_access
rg -n "config\\.yaml.+write|write.+config\\.yaml|subprocess|pip install|bootstrap_3ddfa|build\\.sh" app
rg -n "embedding|ciphertext|master_key|rtsp://" app
```

Review every hit. Permitted hits are the explicit manual `export_png`, redaction/exclusion code, terminal guidance text, and in-memory enrollment handling. Any automatic media write, config mutation, GUI subprocess execution, or secret serialization is a release blocker.

- [ ] **Step 3: Use the explicitly requested review skills**

Invoke `review-agent` in read-only mode against the final diff, then apply `superpowers:receiving-code-review` to verify each finding against the current source before changing code. Reject feedback that conflicts with the approved constraints; implement only confirmed issues.

After fixes, rerun:

```bash
.venv/bin/pytest -q
.venv/bin/python -m compileall -q src app
git diff --check
```

- [ ] **Step 4: Run the desktop and camera smoke test on the user's graphical session**

```bash
.venv/bin/python -m app --config config.yaml
```

Record evidence for:

1. diagnostics render even after deliberately making one model path unavailable;
2. webcam requests 640×480 and reports actual resolution;
3. camera, inference, and render FPS plus latency/drop counters update;
4. UI remains responsive during inference and source reconnect;
5. box, 68 landmarks, pose, quality, recognition, consensus, and liveness overlays can be toggled;
6. dry-run creates no attendance row;
7. enabling attendance creates one `matched_test` row and cooldown suppresses duplicates;
8. enrollment rejects bad frames and commits exactly eight encrypted templates;
9. cancel creates no partial person/template rows;
10. JSON, CSV, proposed YAML, and manual PNG export only after button clicks;
11. `config.yaml` hash is unchanged and no automatic image/video files appear;
12. stop/close releases the camera and leaves no worker thread.

For RTSP, use a local test URL with credentials redacted from screenshots and exported reports.

- [ ] **Step 5: Write the validation record**

Create `docs/SYSTEM_AUDIT_2026-07-31.md` first. Re-read the supplied terminal capture at `/home/huynn/.codex/attachments/9469e805-4481-4075-bd68-061a5f620c51/pasted-text-1.txt`, then record:

- terminal error signatures and root-cause evidence;
- exact 3DDFA origin, commit, clean/detached status, and adapter call path proving it is used;
- baseline native `cpu_nms` failure and post-bootstrap result;
- the orphaned Cython/build-mask defect and fix;
- the second-template-versus-second-identity defect and fix;
- other verified findings that remain outside this dashboard scope, with file/line evidence and severity;
- a table with `Fixed`, `Still present`, `Not reproduced`, or `Runtime verification required`.

Do not mark a finding fixed from code intent alone; cite the test/command that proves it.

Create `docs/QA_DASHBOARD_VALIDATION.md` with:

```markdown
# QA Dashboard Validation

## Automated evidence

- Test command and pass count:
- Compile command:
- Native/model validation:
- Privacy search review:

## Desktop evidence

- Display environment:
- Source and actual resolution:
- Capture/inference/render FPS:
- End-to-end latency:
- Dropped frames:
- Responsive/reconnect result:

## Functional evidence

- Overlay layers:
- Enrollment 8/8 and encrypted-row count:
- Dry-run event count:
- Enabled attendance event/cooldown:
- Exported JSON/CSV/YAML/PNG paths:
- config.yaml SHA-256 before/after:
- Automatic media search:

## Remaining limitations

- Challenge liveness security level: challenge_only
- Physical door actuation: not exposed
- Hardware-specific observations:
```

Do not fill an unexecuted desktop item with “passed”; mark it `NOT RUN — graphical session required`.

- [ ] **Step 6: Final verification commit**

```bash
git add docs/SYSTEM_AUDIT_2026-07-31.md docs/QA_DASHBOARD_VALIDATION.md
git add app src tests scripts pyproject.toml requirements-3ddfa.txt README.md
git commit -m "docs: record QA dashboard validation"
git status --short --branch
git log --oneline --decorate -15
```

Expected: implementation branch clean, every automated check current, and real-runtime gaps explicitly distinguished from verified behavior.

---

## Plan Self-Review Checklist

- Spec 3/14 dependency and blocker coverage: Tasks 1–2.
- Spec 5–8 core contracts, workers, timing, state, and side-effect separation: Tasks 3, 6, and 9.
- Spec 9 diagnostics/degradation: Tasks 1, 5, 9, and 10.
- Spec 10 tuning/layout/overlays: Tasks 7, 9, and 10.
- Spec 11 transactional guided enrollment: Tasks 4, 8, 9, and 11.
- Spec 12 attendance behavior: Tasks 2, 3, 9, and 11.
- Spec 13 retention/export/redaction: Tasks 5, 7, 9, 10, and 11.
- Spec 15–17 errors, tests, acceptance, and honest runtime evidence: Tasks 6, 9, 11, and 12.
- Every design acceptance criterion maps to Tasks 1–12.
- Native `cpu_nms` failure is tested and remains visible instead of being hidden by file-only validation.
- GUI dependency installation occurs only from terminal tasks.
- Identity-level runner-up scoring is corrected before multi-template enrollment.
- Pure evaluation is implemented before controller attendance gating.
- Dry-run and write cooldowns are separate; failed writes do not consume cooldown.
- Enrollment persistence is all-or-nothing.
- Latest-frame capacity is one and concurrency tests use bounded waits.
- Session tuning is immutable and never writes `config.yaml`.
- Reports are numeric/redacted; PNG requires an explicit call.
- GUI tests remain headless, while real display/camera evidence is explicitly required.
- Review-agent and receiving-code-review are reserved for the completed implementation diff.
- No implementation task calls a subagent; inline execution remains compatible with the user's requested `executing-plans` skill.
