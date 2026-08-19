# Security Model

## Protected assets

- Face embeddings and identity linkage.
- Template-encryption master key and per-controller Face Assertion signing keys.
- Attendance history.
- RTSP and database credentials.
- Model files and application configuration.

## Template encryption

For every profile, the system generates a random 32-byte DEK. The float32 embedding is encrypted with AES-GCM using a random 12-byte nonce. The DEK is wrapped with a 32-byte master key using a second AES-GCM operation and independent nonce. AAD binds profile ID, person ID, model name, model version, and vector dimension.

Hashing an embedding with a normal password hash is not used because independent captures are approximate vectors rather than identical byte strings.

## Operational controls

- Key file must be mode `0600` or stricter on POSIX.
- Keep key backup separate from database backup.
- Run management API on loopback or behind authenticated TLS reverse proxy.
- Keep RTSP inside a trusted network or VPN.
- Run the service with a dedicated non-root account.
- Restrict read access to config, models, data, and logs.
- Revoke templates and deactivate identities on offboarding. The Local Face QA
  Dashboard exposes this as the `*002` command (identity list with a
  two-step confirm delete); it revokes every active template and
  deactivates the person in one transaction, pushes a live template refresh
  to any running recognition session, and never decrypts a template just to
  render the list. Attendance history for that person is kept, not erased,
  so the audit trail survives offboarding.
- Do not log frames, embeddings, secrets, or full credential-bearing URLs.

## Anti-spoofing boundary

Two independent liveness layers run before a Face Assertion can be issued:

- **Active**: the head-turn challenge (`liveness.py`) proves the subject can follow a
  randomized pose prompt in real time.
- **Passive**: MiniFASNet V1SE + V2 (`passive_liveness.py`) score each frame for
  print/replay/mask spoofing artifacts; the pipeline only reports `liveness_security ==
  "pad"` once the averaged real-probability clears `pad_real_threshold`.

Neither layer alone, nor their combination, is a substitute for an ISO/IEC 30107-style
PAD certification. MiniFASNet is a lightweight, general-purpose passive PAD model — it has
not been benchmarked against the specific cameras, lighting, print stock, or display
hardware an attacker would use against your deployment. Do not treat it as a certified PAD
provider; treat clearing it as a necessary, not sufficient, condition for trust. The face
node must not emit a Face Assertion when `require_pad_for_assertion` is disabled or when
MiniFASNet has not passed. The ESP32 controller independently combines that assertion with
any required RFID, fingerprint, or PIN factor and remains the only component allowed to
control the relay.
