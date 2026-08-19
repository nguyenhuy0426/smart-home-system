# Local Face QA Dashboard — Design Specification

**Status:** Approved design, ready for implementation planning

**Date:** 2026-07-30

**Project:** `secure-face-access-3ddfa`

**UI toolkit:** Python + CustomTkinter

## 1. Objective

Add a standalone local desktop application that reuses the existing face-access core and lets an operator evaluate the system from a webcam, video source, or RTSP stream. The application must expose the complete QA path—detection, 3D landmarks, pose, quality gates, recognition, temporal consensus, liveness, enrollment, and optional attendance recording—without blocking the UI thread.

The dashboard is a diagnostic and calibration tool. It is not a door-control console. It opens even when models or native extensions are unavailable, explains each failed prerequisite, and disables only the dependent features.

## 2. Approved Product Decisions

- Use a standalone `app/` package and launch it with `.venv/bin/python -m app`.
- Reuse `src/face_access`; do not duplicate the recognition pipeline in the GUI.
- Use CustomTkinter for a modern dense QA interface.
- Use layout B+: live image and overlay at roughly 70% width, inspector and QA metrics at roughly 30%.
- Support webcam and RTSP directly; retain a file source when already supported by the core.
- Request 640×480 by default for the dashboard session and target at least 15 FPS when the source and hardware permit.
- Drop stale frames instead of building a processing backlog.
- Start attendance in dry-run mode on every application launch.
- Only record attendance after the operator enables the `Ghi attendance` switch.
- Keep the `matched_test` decision while the recognition threshold is not calibrated.
- Support guided enrollment with eight accepted samples.
- Never automatically save a source frame, crop, image, or video.
- Persist only encrypted biometric templates and explicitly enabled attendance events. Numeric QA samples may be kept in a bounded temporary session spool for report generation.
- Export detailed JSON, aggregate CSV, and a PNG snapshot only after an explicit operator action.
- Let the operator change thresholds for the current session, compare them with the loaded baseline, and export a proposed configuration. Never modify `config.yaml`.
- Never install packages, build native extensions, or download models from inside the GUI.

## 3. Current Baseline and Known Blockers

The local upstream checkout is present at `third_party/3DDFA_V2`, points to `https://github.com/cleardusk/3DDFA_V2.git`, and is at commit `1b6c67601abffc1e9f248b291708aef0e43b55ae` in detached-HEAD state. The application already integrates it through `face_access.threeddfa.ThreeDdfaAdapter`; it is not merely cloned and unused.

The following baseline facts affect implementation:

- Tk 8.6 and `PIL.ImageTk` are available in `.venv`.
- CustomTkinter is not yet installed.
- `FaceBoxes.utils.nms.cpu_nms` cannot currently be imported, so the 3DDFA analysis path cannot run.
- Existing asset validation checks model files but does not prove that the native NMS module imports.
- `scripts/setup_env.sh` does not reliably install Cython before the upstream native build.
- The upstream build script can mask native compilation failure; the project bootstrap must independently validate the resulting import and fail clearly.
- The matcher currently chooses the second-best template, not the second-best identity. Multiple templates for one person can therefore produce a false `ambiguous_match`. Because the dashboard shows recognition quality and enrollment creates multiple templates per identity, identity-level runner-up scoring is part of this feature's correctness scope.

The GUI must report these conditions but must not attempt to repair them.

## 4. Scope

### 4.1 Included

- Desktop shell, live preview, source controls, overlays, inspector, metrics, diagnostics, session settings, enrollment wizard, attendance control, and export flows.
- A thin detailed-result seam in the existing core so the GUI receives structured data instead of parsing drawn pixels or log text.
- Explicit side-effect gating for attendance.
- Transactional multi-sample enrollment.
- Identity-level recognition ambiguity calculation.
- Dependency and bootstrap changes required to install CustomTkinter and make native NMS build failure observable.
- Automated unit and integration tests plus a desktop smoke-test procedure.

### 4.2 Excluded

- Automatic model download, package installation, native compilation, or configuration repair from the GUI.
- Automatic image, crop, or video recording.
- Editing `config.yaml` from the GUI.
- Physical door actuation or controls that enable it.
- Replacement of 3DDFA_V2, SFace, the encrypted-template format, or the existing database.
- Claiming production-grade passive presentation-attack detection. Existing head-motion liveness remains `challenge_only`.
- Unrelated repository hardening unless it is required for a listed acceptance criterion.

## 5. Proposed Package Structure

```text
app/
├── __init__.py
├── __main__.py
├── controller.py
├── workers.py
├── diagnostics.py
├── enrollment.py
├── metrics.py
├── reporting.py
└── ui/
    ├── __init__.py
    ├── dashboard.py
    ├── live_view.py
    ├── inspector.py
    ├── diagnostics.py
    └── enrollment.py
```

Responsibilities:

- `__main__.py`: parse only dashboard launch options, load the controller, and start the Tk main loop.
- `controller.py`: own the application state machine, capability flags, worker lifecycle, session settings, attendance gate, enrollment mode, and export commands.
- `workers.py`: implement capture and inference workers, latest-frame exchange, result queue, cancellation, and bounded shutdown.
- `diagnostics.py`: run read-only prerequisite checks and produce a capability matrix.
- `enrollment.py`: implement the eight-sample pose wizard and its in-memory staging session.
- `metrics.py`: keep bounded numeric observations and calculate aggregate QA values.
- `reporting.py`: sanitize and export JSON, CSV, suggested configuration, and manually captured PNG files.
- `ui/*`: render views and translate operator actions into controller commands. UI modules must not call OpenCV capture, inference, repository, or file export directly.

## 6. Runtime Architecture

```text
Camera / RTSP / File
          |
          v
    CaptureWorker
          |
          v
 LatestFrameBuffer (capacity 1; overwrite stale frame)
          |
          v
   InferenceWorker
          |
          v
 Existing face_access core + detailed result seam
          |
          v
 Bounded ResultQueue
          |
          v
 CustomTkinter main thread polls with after()
          |
          +--> Live overlay and inspector
          +--> Numeric QA session spool
          +--> Enrollment staging
          +--> Attendance gate and repository
```

### 6.1 Threading Rules

- Tk widgets and `ImageTk.PhotoImage` objects are created and updated only on the Tk main thread.
- Capture and inference run outside the Tk main thread.
- `LatestFrameBuffer` stores at most one not-yet-processed frame. A new frame replaces the old one atomically.
- The result queue is bounded. When rendering falls behind, intermediate preview results may be replaced; control and error events must not be discarded.
- Worker exceptions become structured controller events and never terminate the UI main loop silently.
- Source stop and application close signal cancellation, release `cv2.VideoCapture`, join workers with a bounded timeout, and leave the UI in a deterministic state.

### 6.2 Timing and FPS

Each captured frame receives a monotonically increasing frame ID plus monotonic capture and inference timestamps. The dashboard shows:

- capture FPS;
- inference FPS;
- rendered FPS;
- end-to-end frame latency;
- dropped/replaced frame count;
- current source resolution.

The 15 FPS target is a performance objective, not a false guarantee. If the source, decoder, CPU, or model cannot sustain it, the dashboard displays the measured value and warning state.

## 7. Core Detailed-Result Contract

The existing `RecognitionPipeline.process()` and `draw_decisions()` behavior remains available to CLI/API callers. The core gains a structured evaluation path used by the dashboard.

The detailed frame result contains:

- frame ID and timestamps;
- source metadata and dimensions;
- total analysis latency and stage timings when available;
- a list of per-face evaluations;
- preview-compatible `FaceDecision` values;
- attendance eligibility and write outcome;
- frame-level warnings or recoverable errors.

Each per-face evaluation contains:

- track ID;
- bounding box and detector score;
- 68 sparse landmarks;
- yaw, pitch, and roll;
- face size, crop validity, blur variance, and pass/fail reason for every quality gate;
- recognition best identity, best score, second-best identity score, score margin, threshold, and match reason;
- temporal-consensus hits, window size, and state;
- liveness status, prompt, security level, and progress;
- authorization decision for diagnostics only;
- attendance candidate state without implying that a database write occurred.

The detailed result must not contain an embedding in any UI-facing or report-facing serialization. Embeddings may exist only in memory long enough for matching or enrollment encryption.

### 7.1 Side-Effect Separation

The dashboard calls the detailed evaluation path with attendance writes disabled unless the application-level `Ghi attendance` gate is on. A structured attendance candidate is emitted after match, liveness, consensus, and threshold labeling. The controller owns the write cooldown because only it knows whether attendance persistence is enabled and successful.

When the gate is enabled, the controller checks write-cooldown eligibility and records the candidate through `FaceRepository.record_event()`. The write cooldown advances only after a successful database commit. When disabled, the same decision is shown and counted with a separate dry-run cooldown simulation but is not written and does not consume the write cooldown. Repository failure disables further attendance writes for the session, reports the error, and leaves live QA running.

Compatibility wrappers may preserve existing CLI behavior, but all new dashboard entry points must explicitly pass the attendance mode rather than inherit an unsafe default.

### 7.2 Identity-Level Matching

The matcher must first reduce template scores to the best score per identity. It then compares the best identity against the second-best distinct identity. The winning template ID remains available for diagnostics, but another template belonging to the winning identity cannot cause an ambiguity rejection.

Regression tests must cover:

- two high-scoring templates belonging to one person;
- a close runner-up belonging to a different person;
- threshold failure;
- insufficient identity margin;
- non-finite and dimension-mismatched vectors.

## 8. Application State Model

The controller has these top-level states:

- `IDLE`: diagnostics are visible; no source worker is active.
- `STARTING`: source and inference startup are in progress.
- `LIVE_DRY_RUN`: live QA is active and attendance writes are off.
- `LIVE_RECORDING`: live QA is active and attendance writes are explicitly on; “recording” refers only to attendance rows, never video.
- `STOPPING`: workers are shutting down.
- `ENROLLING`: enrollment wizard owns accepted samples; attendance is forced off.
- `DIAGNOSTIC_ONLY`: required inference capabilities are unavailable, but diagnostics and safe exports remain usable.
- `ERROR`: a recoverable subsystem error is shown with permitted recovery actions.

Invalid transitions are rejected by the controller. UI button states derive from controller state and capability flags; individual widgets do not infer availability independently.

Starting a new source, entering enrollment, or restarting inference clears tracker, temporal-consensus, liveness, latest-frame, and dry-run simulation state so identities and challenges do not leak between sources. The attendance write cooldown survives source restarts and attendance-toggle changes during the same application run, preventing the operator from bypassing cooldown by reconnecting or toggling the switch.

## 9. Diagnostics and Capability Degradation

On startup, diagnostics run before inference construction. Every check produces `PASS`, `WARN`, or `FAIL`, a concise explanation, technical details suitable for copying, and the capabilities that depend on it.

Required checks:

| Check | Failure effect |
|---|---|
| Python and package imports | Disable the affected subsystem |
| Config parse and referenced paths | Disable source/inference features that depend on invalid values |
| Master key presence and permission policy | Disable repository-backed enrollment and attendance |
| Database connectivity/schema readability | Disable enrollment and attendance; keep dry-run inference |
| SFace model file and ONNX initialization | Disable recognition and enrollment; keep geometry QA if possible |
| 3DDFA model assets and ONNX initialization | Disable geometry, pose, quality, recognition, and enrollment |
| `FaceBoxes.utils.nms.cpu_nms` import | Disable 3DDFA-dependent features and show native-build guidance |
| Camera/RTSP source open | Disable only that live session and allow source correction |
| Writable export destination when chosen | Fail only the requested export |

Diagnostics must distinguish:

- missing dependency;
- missing asset;
- native extension not built;
- incompatible model/runtime;
- permission problem;
- source connectivity problem;
- database problem.

The diagnostics screen may display terminal commands copied from project documentation. It must never execute installation, download, build, permission-changing, or config-changing commands.

## 10. Dashboard UX

### 10.1 Main Layout

The main window uses a dense QA layout:

- top command bar: source type, source value, start/stop, connection state, attendance switch, enrollment, snapshot, and report export;
- left 70%: live 640×480 preview scaled to available space while preserving aspect ratio;
- right 30%: selected-face inspector, quality metrics, recognition, liveness, consensus, and diagnostics summary;
- bottom strip: capture/inference/render FPS, latency, frame drops, resolution, session mode, and last error.

The operator can select a track from the overlay or inspector when multiple faces are present.

### 10.2 Overlay Layers

Overlay layers are independently switchable:

- bounding box and track ID;
- 68 sparse landmarks;
- pose axes plus yaw/pitch/roll values;
- quality status and failed gate;
- identity label and recognition score;
- second-identity margin;
- temporal-consensus progress;
- liveness state and prompt.

Turning off an overlay changes only rendering, not inference or metrics.

### 10.3 Session Threshold Controls

The settings panel exposes session-only controls for:

- cosine match threshold;
- second-identity margin;
- minimum face size;
- blur variance threshold;
- maximum absolute yaw;
- maximum absolute pitch;
- maximum absolute roll;
- temporal window and required hits where their valid relationship can be enforced.

Each control shows:

- baseline value loaded from configuration;
- current session value;
- valid range;
- reset-to-baseline action;
- impact on the currently selected frame/track when recomputation is supported.

The comparison panel reports baseline versus session outcomes and aggregate deltas, including pass rate, match rate, ambiguity rate, and mean score margin. Changing a slider never writes `config.yaml`.

`Xuất cấu hình đề xuất` opens a save dialog and writes a new operator-selected YAML file containing only proposed overrides plus source config fingerprint, timestamp, and QA summary. Secrets, database URLs with credentials, and RTSP credentials are excluded or redacted.

## 11. Enrollment Wizard

Enrollment is available only when geometry, quality, recognition, encryption key, and database capabilities pass.

### 11.1 Flow

1. Select an active person or enter employee code and display name for a new person.
2. Confirm that attendance recording is off; entering enrollment forces dry-run.
3. Show the current requested pose, progress, quality failures, and corrective guidance.
4. Accept only a frame that passes all quality gates and satisfies the requested pose/distance bucket.
5. Extract one normalized SFace embedding and hold it only in the enrollment session's memory.
6. Continue until all eight slots are accepted.
7. Present a final summary and explicit `Lưu enrollment` action.
8. Save the person and all eight encrypted templates in one database transaction.

### 11.2 Required Eight Samples

- 2 front;
- 2 left;
- 2 right;
- 1 slightly nearer;
- 1 slightly farther.

Pose buckets use the current measured geometry and documented session thresholds. Near/far guidance uses relative face-box size compared with accepted front samples rather than an uncalibrated physical-distance claim.

A sample is unique only when it has a new frame ID, satisfies a minimum acceptance interval, and is not too similar in capture timing/pose to the immediately preceding accepted sample. A rejected frame is never counted.

Cancel, application close, source loss, model error, or save failure discards staged embeddings and leaves no partial person or template rows. The repository therefore needs a transactional bulk-enrollment operation; eight calls that commit independently are not acceptable.

No enrollment frame or aligned face crop is written to disk. Reports may include counts and numeric quality summaries, never embeddings or biometric pixels.

## 12. Attendance Behavior

- Every application start resets the attendance switch to off, regardless of the previous session.
- Starting live view enters `LIVE_DRY_RUN`.
- The operator must explicitly enable `Ghi attendance` during the current session.
- Enabling is unavailable when repository diagnostics fail.
- Enrollment always turns attendance off.
- Recording still requires a valid match, temporal consensus, cooldown eligibility, and existing authorization labeling.
- Dry-run cooldown results are diagnostic only. They never suppress a later write after attendance is enabled.
- A successful attendance write starts the write cooldown. A failed write does not, and toggling or reconnecting does not reset it during the application run.
- When `threshold_calibrated` is false, a written test event uses decision `matched_test`.
- When calibrated, the existing permitted attendance decision is used.
- Cooldown applies equally to test and calibrated records and remains keyed by person and event type.
- Toggle state, attempted writes, successful event IDs, skipped cooldowns, and failures appear in numeric/report audit data.
- The dashboard exposes no control that enables physical door actuation.

## 13. Data Retention and Export

### 13.1 Automatic Retention

The application automatically retains only:

- encrypted biometric templates after an explicit completed enrollment save;
- attendance rows while `Ghi attendance` is enabled;
- bounded numeric QA observations for the active session.

Live frames, aligned crops, and rendered preview images remain in memory and are overwritten. The application does not create an image cache, video file, rolling recording, or automatic screenshot.

Numeric session observations may use a bounded in-memory buffer and a private temporary JSONL spool when needed for long sessions. The spool contains no pixels, embeddings, encryption material, full RTSP credentials, or secrets. It is closed and removed on normal exit; a stale-spool cleanup policy removes abandoned app-owned spools on a later launch.

### 13.2 Manual Snapshot

`Chụp PNG` captures only the currently displayed rendered frame after a button click. The user selects the destination. The PNG may include enabled overlays, but it must not include hidden raw embeddings or secrets. Cancellation writes nothing.

### 13.3 Detailed JSON Report

The JSON report includes:

- schema version and application version;
- session ID and start/end/export timestamps;
- sanitized source metadata;
- diagnostics and capability state;
- baseline and session threshold values;
- performance aggregates;
- per-frame numeric observations;
- per-face geometry, quality, match, consensus, and liveness observations;
- enrollment numeric summary when applicable;
- attendance mode and write outcomes;
- errors and recovery events.

It excludes pixels, embeddings, keys, template ciphertext, database credentials, and unredacted RTSP credentials.

### 13.4 Aggregate CSV Report

The CSV is analysis-friendly and contains one aggregate row per source session and track/identity outcome group. Columns include session/source identifiers, time range, frame/face counts, quality pass rate, mean and percentile latency, capture/inference/render FPS, drop count, pose summaries, blur summaries, match/ambiguity rates, score and margin summaries, liveness outcomes, consensus outcomes, attendance mode, and successful/skipped/failed write counts.

All exported files use explicit schema versions. Export is atomic: write to a sibling temporary file, flush, then replace the chosen destination. A failed export must not leave a file that appears complete.

## 14. Dependency and Bootstrap Changes

Implementation must:

- add CustomTkinter to project dependencies;
- install and verify it in `.venv`;
- make Cython installation an explicit prerequisite before building 3DDFA native modules;
- make `scripts/bootstrap_3ddfa.sh` fail when the native build fails or when `FaceBoxes.utils.nms.cpu_nms` cannot be imported afterward;
- extend asset/runtime validation so file presence is not reported as full 3DDFA readiness;
- document commands to repair dependencies outside the GUI.

The upstream checkout stays in `third_party/3DDFA_V2`; application modules import it through the existing adapter boundary. The GUI does not fork, vendor, or silently modify upstream source.

## 15. Error Handling

- Source loss: show reconnect state and use the existing bounded retry policy; do not replay stale frames.
- Inference failure: keep the window open, surface the stage and exception type, disable dependent controls, and permit retry after operator action.
- No face or rejected quality: normal QA outcome, not a modal error.
- Database/key failure: stop attendance writes and enrollment persistence; retain live dry-run analysis where models work.
- Report failure: show the chosen path and safe error message; keep session data available for another attempt.
- Enrollment failure: persist nothing and keep the staged session available only when retry is safe; otherwise discard it explicitly.
- Shutdown timeout: release reachable resources, report the worker that did not stop, and avoid hanging the Tk main loop indefinitely.

Logs and UI messages must not include raw embeddings, secret key bytes, full database credentials, or RTSP passwords.

## 16. Testing Strategy

### 16.1 Unit Tests

- application state transitions and invalid-transition rejection;
- latest-frame overwrite and stale-frame drop accounting;
- bounded result queue behavior;
- worker cancellation and source release;
- detailed result serialization without embeddings;
- diagnostics capability dependency mapping;
- session threshold baseline/current/reset behavior;
- suggested-config redaction and no `config.yaml` mutation;
- metrics aggregation and schema versions;
- JSON/CSV atomic export and redaction;
- enrollment pose quotas, quality rejection, uniqueness, cancel, and eight-sample completion;
- transactional bulk enrollment rollback;
- attendance dry-run default, explicit enable, cooldown, `matched_test`, and repository-failure fallback;
- identity-level second-best matching.

### 16.2 Integration Tests

Use fake frame sources, deterministic analyzer/recognizer outputs, and a temporary encrypted repository to test:

- controller → capture → inference → UI event flow without Tk widget dependencies;
- stale-frame replacement under slow inference;
- complete eight-sample enrollment and encrypted persistence;
- no attendance row in dry-run and one cooldown-respecting row when enabled;
- report generation from a deterministic session;
- degraded startup with missing `cpu_nms`, missing model, missing key, and unavailable database.

### 16.3 Existing Regression Suite

Run the complete existing test suite after core changes. CLI and API paths must remain importable and existing commands must retain their documented behavior unless a safety correction is explicitly documented.

### 16.4 Desktop Smoke Test

The implementation environment currently has no active graphical display, so automated checks can validate imports, controller behavior, and headless components but cannot prove that a real window renders. Final handoff must include a bounded desktop smoke procedure for the user's graphical session:

1. launch `.venv/bin/python -m app`;
2. confirm diagnostics render even when 3DDFA is unavailable;
3. start a webcam at requested 640×480;
4. observe UI responsiveness, overlays, FPS, latency, and dropped-frame count;
5. confirm dry-run produces no attendance row;
6. enable attendance and confirm cooldown behavior;
7. complete/cancel enrollment and verify no image files were created;
8. manually export JSON, CSV, suggested YAML, and PNG;
9. stop and close without a lingering camera handle or worker.

Real camera/RTSP performance, model correctness, and display rendering remain runtime evidence and must not be claimed from headless tests alone.

## 17. Acceptance Criteria

The feature is accepted when:

1. `.venv/bin/python -m app` opens the dashboard on a graphical session.
2. Missing models or `cpu_nms` lead to diagnostic-only mode, not application exit.
3. No GUI action automatically installs, builds, downloads, changes permissions, or edits `config.yaml`.
4. Webcam and RTSP sources use a latest-frame-only path with requested 640×480 defaults.
5. UI controls remain responsive during capture, reconnect, and inference.
6. Bounding box, landmarks, pose, quality, recognition, consensus, and liveness overlays/metrics are available when their capabilities pass.
7. The dashboard reports measured FPS/latency and clearly warns when the 15 FPS target is not met.
8. Session slider changes can be reset, compared with baseline, and exported to a new proposed YAML file.
9. Enrollment saves exactly eight quality-passing guided samples in one transaction and stores only encrypted templates.
10. Attendance is dry-run by default, requires explicit enable, honors cooldown, and uses `matched_test` while uncalibrated.
11. A database failure disables enrollment/attendance but does not stop model-only QA.
12. No image/video is saved automatically; JSON, CSV, proposed YAML, and PNG are written only through explicit export actions.
13. Reports contain no embeddings, pixels in JSON/CSV, keys, ciphertext, or unredacted credentials.
14. Multiple templates for the same identity no longer create a false second-best ambiguity.
15. Existing tests and new bounded tests pass, and unresolved real-display or real-camera validation is reported honestly.

## 18. Implementation Boundary

This specification authorizes the dashboard and the directly required core/bootstrap corrections above. It does not authorize broad refactoring of unrelated modules. Any newly discovered issue that is not required for an acceptance criterion must be documented separately and left unchanged unless the user expands scope.
