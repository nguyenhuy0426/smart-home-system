# Secure Face Access with 3DDFA_V2 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Deliver a downloadable Ubuntu 24.04 face-recognition MVP integrating 3DDFA_V2 with encrypted enrollment, temporal matching, attendance, and fail-closed Face Assertion eligibility for an external controller.

**Architecture:** Keep third-party vision code behind adapters. Domain matching, security, storage, tracking, liveness, and attendance remain testable without camera/model dependencies. Runtime assets are installed by pinned bootstrap scripts.

**Tech Stack:** Python 3.11, OpenCV 4.10, ONNX Runtime, PyTorch CPU, 3DDFA_V2, SFace, SQLAlchemy 2, cryptography AESGCM, FastAPI, pytest.

## Global Constraints

- Ubuntu 24.04 host; Python 3.11 environment recommended for 3DDFA_V2 compatibility.
- ESP32-CAM only streams frames.
- No hardcoded secrets or biometric image retention by default.
- Face Assertion emission is disabled by default and fails closed; the face node never owns the relay.
- Public model and dataset licenses must be checked before commercial deployment.

---

### Task 1: Domain types, encryption, and template matching
- [ ] Write failing tests for vector validation, AES-GCM envelope encryption, cosine matching, and ambiguity margin.
- [ ] Implement focused modules and make tests pass.

### Task 2: Tracking, liveness, and attendance decisions
- [ ] Write failing tests for IoU track continuity, temporal consensus, challenge sequence, and cooldown.
- [ ] Implement minimal state machines and make tests pass.

### Task 3: SQL persistence and encrypted repository
- [ ] Write repository tests using temporary SQLite.
- [ ] Implement SQLAlchemy models and encrypted profile/event repositories.

### Task 4: 3DDFA_V2 and SFace adapters
- [ ] Implement path-safe loading of FaceBoxes_ONNX and TDDFA_ONNX at a pinned upstream commit.
- [ ] Convert 68 landmarks into OpenCV's documented 15-value face row and call real `FaceRecognizerSF` APIs.
- [ ] Add asset validation and smoke-test diagnostics.

### Task 5: Camera, enrollment, recognition pipeline, API, and CLI
- [ ] Implement reconnecting OpenCV frame source.
- [ ] Implement enrollment without raw-image persistence.
- [ ] Implement recognition loop, attendance recording, preview, health endpoint, and CLI commands.

### Task 6: Packaging, documentation, and verification
- [ ] Add Ubuntu install/bootstrap/model scripts and configuration examples.
- [ ] Document architecture, security limits, training decision, calibration, webcam and RTSP usage.
- [ ] Run unit tests, compile checks, archive inspection, and generate ZIP.
