# Room-scoped RTSP camera design

Date: 2026-08-01

## Objective

Allow a smart-home administrator to configure one RTSP camera for each room. The
camera plays inside that room's detail screen and can be expanded to full screen.
The shared configuration is stored in Firebase so every member of the home can
view the camera, while only `device_admin` members can add, replace, or remove it.

The implementation must preserve the app's current visual language. New cards,
dialogs, controls, loading states, and errors use the existing colors, typography,
rounded geometry, translucent layers, and liquid-glass styling.

## Confirmed product decisions

- Camera configuration is shared through Firebase, not stored only on one phone.
- Each room has at most one camera.
- Saving a new camera replaces the previous camera only after the new stream has
  been validated successfully.
- Only `device_admin` users can configure or remove a camera. Other home members
  can view it.
- The app accepts RTSP cameras exposed through a public IP address or hostname and
  modem/router NAT port forwarding.
- Supported input includes URLs without credentials and URLs containing standard
  user/password credentials, for example:
  - `rtsp://camera-host/path`
  - `rtsp://user:password@camera-host:port/path`
- The stream plays inline in the room camera panel. Tapping the video opens a
  full-screen view.
- On Wi-Fi, the room screen starts the configured stream automatically.
- On a cellular connection, the app waits for the user to press **Play camera**.
- The app tests the stream before saving and saves only after real video output is
  available.
- The configuration form asks only for the RTSP URL. The display name is generated
  as `Camera — <room name>`.
- LibVLC Android is the selected playback engine because the requirement covers
  heterogeneous RTSP cameras and the user's deployed stream already works in VLC.

## Scope

### Included

- Shared camera configuration keyed by home and room.
- Admin-only configuration UI and Firebase writes.
- Inline and full-screen RTSP playback.
- Wi-Fi/cellular autoplay policy.
- Connection validation before persistence.
- Loading, empty, playing, stopped, and error UI states.
- Masking credentials in the configuration UI and excluding URLs from logs and
  user-facing errors.
- Firebase rules required for member reads and `device_admin` writes.
- Tests for model parsing, persistence behavior, permissions, playback state, and
  lifecycle behavior.

### Excluded

- Cloud video recording, snapshots, playback history, and detection overlays.
- PTZ camera controls.
- Multiple cameras in one room.
- A gateway relay, transcoding service, VPN, or WebRTC/HLS conversion.
- Automatic camera discovery.
- A promise to support every proprietary RTSP implementation. Compatibility is
  verified by actually opening the entered stream on the target Android device.

## User experience

### Room detail screen

The existing camera placeholder becomes a live video surface while keeping the
current card proportions and visual hierarchy. It has these states:

1. **Not configured** — show the existing camera treatment and the text
   `Chưa có camera trong phòng này`.
2. **Waiting on cellular** — show `Phát camera`; no network connection is opened
   until the user presses it.
3. **Connecting** — show a liquid-glass loading layer and
   `Đang kết nối camera…`.
4. **Playing** — show video, the red `TRỰC TIẾP` pill, and a full-screen affordance.
5. **Disconnected or failed** — show a concise message and `Thử lại`.
6. **Offline** — show `Không có kết nối mạng` without repeatedly attempting to
   reconnect.

Administrators see a liquid-glass row labeled `Cài đặt camera RTSP` below the
camera panel. It remains available whether a camera is absent or already
configured. Non-admin members do not see this row.

### Configuration dialog

Selecting `Cài đặt camera RTSP` opens a liquid-glass dialog titled
`Cài đặt camera — <room name>`. It contains one URI-oriented input and two
actions: `Kiểm tra và lưu` and `Hủy`.

If the URL contains user information, the input is obscured by default and offers
an eye control for temporary visibility. The dialog never displays the URL in an
error message. While validating, editing is disabled and the dialog shows
`Đang kiểm tra kết nối…`.

For replacement, the currently saved value may be loaded into the obscured field.
The old Firebase value remains authoritative until both stream validation and the
subsequent Firebase write succeed.

### Full-screen playback

Tapping a playing video opens a full-screen surface with back, live-status, and
retry controls. The implementation reuses the active playback session and moves
its video output between inline and full-screen surfaces when LibVLC supports the
transition reliably. It must never run two players for the same room during a
surface or orientation transition. Returning closes only the full-screen surface
and restores the room screen.

## Firebase model

Camera data is isolated from the existing room representation:

```text
homes/{homeId}/roomCameras/{roomId}
```

One room key contains one record:

```json
{
  "rtspUrl": "rtsp://user:password@host:port/path",
  "updatedBy": "firebase-user-uid",
  "updatedAtEpochMs": 1785510000000
}
```

Using `roomCameras` avoids converting the existing `rooms/{roomId}` value between
its supported string and object representations. It also gives camera permissions
and validation a focused rules boundary.

The Android data layer adds an immutable room-camera model and parses
`roomCameras` alongside the current home snapshot. A repository owns writes and
deletes. The controller exposes operations to validate-and-save and remove a
camera without placing Firebase logic in a Fragment.

Deleting a room also deletes `roomCameras/{roomId}`. The two paths should be
removed through one Firebase multi-location update so clients do not observe an
orphan camera configuration.

## Authorization and data validation

Firebase remains deny-by-default.

- A signed-in member of a home may read that home's camera configuration through
  the existing home membership read boundary.
- A write to `roomCameras/{roomId}` is accepted only when the authenticated member
  has role `device_admin`.
- A non-null record requires `rtspUrl`, `updatedBy`, and `updatedAtEpochMs`.
- `updatedBy` must equal `auth.uid`.
- The target room must exist under `homes/{homeId}/rooms/{roomId}`.
- `rtspUrl` must be a bounded string and start with `rtsp://`.
- Deletes remain allowed to `device_admin` users.

Client-side checks improve feedback but do not replace Firebase Rules.

## Playback architecture

`RtspPlayerController` is the lifecycle boundary around LibVLC. Its public state
is independent from LibVLC event constants and includes:

- `IDLE`
- `WAITING_FOR_CELLULAR_CONFIRMATION`
- `CONNECTING`
- `PLAYING`
- `ERROR`
- `RELEASED`

The controller accepts a video surface, a sanitized camera configuration, and a
network policy. It owns only one LibVLC media/player session, maps player callbacks
to app-level states, and releases native resources when the room is no longer
visible.

The RTSP URL must not be included in `toString()`, exceptions forwarded to UI,
analytics, debug logging, or saved-instance state. The raw value exists only in
the Firebase model, the masked admin input, and the active media object required
for playback.

## Validate-before-save flow

1. Reject a blank URL, an unsupported scheme, illegal URI syntax, or an excessively
   long value locally.
2. Confirm that a network is available.
3. Create an isolated, muted validation player without stopping the currently
   configured camera.
4. Attempt playback for up to 12 seconds.
5. Treat validation as successful only when LibVLC reports usable video output,
   not merely a successful RTSP control connection.
6. Release the validation player on success, error, timeout, dialog dismissal, or
   lifecycle destruction.
7. On success, write the record to Firebase using a server-derived timestamp.
8. Close the dialog and switch to the new camera only after the write succeeds.

If playback succeeds but Firebase fails, show
`Camera phát được nhưng chưa thể lưu cấu hình` and retain the previous record.

## Network and lifecycle policy

- Wi-Fi on entry: start automatically.
- Cellular on entry: enter `WAITING_FOR_CELLULAR_CONFIRMATION`.
- User confirms cellular playback: play until the room is left, the stream fails,
  or connectivity policy changes again.
- Wi-Fi changes to cellular during playback: stop and require a new confirmation.
- Cellular changes to Wi-Fi while the room is visible: start automatically.
- No network: stop retry loops and show the offline state.
- Leaving the room: detach the surface, stop playback, unsubscribe network
  callbacks, and release native resources.
- Re-entering the room: apply the policy again from current connectivity.

Automatic retries must be bounded. A manual `Thử lại` remains available after a
terminal attempt so a broken public endpoint does not cause an endless reconnect
or consume mobile data silently.

## Error behavior

The UI reports only conclusions the app can establish:

- `Link RTSP không hợp lệ.`
- `Không có kết nối mạng.`
- `Không thể kết nối camera.`
- `Camera không trả về hình ảnh.`
- `Định dạng camera chưa được hỗ trợ.`
- `Bạn không có quyền thay đổi camera.`

When the underlying player exposes only a generic failure, the UI uses
`Không thể phát camera` rather than guessing that credentials, codec, server, or
NAT is specifically responsible. Error details retained for diagnostics must be
sanitized before logging.

## Visual consistency

The implementation reuses existing color and dimension resources where possible.
New liquid-glass assets follow the established app treatment:

- translucent dark surfaces over the existing room background;
- soft light borders rather than opaque strokes;
- rounded cards and pill controls consistent with the current camera and room UI;
- existing primary, secondary, accent, and danger colors;
- the current sans-serif hierarchy and spacing rhythm;
- restrained elevation and no unrelated redesign of the room or device list.

The video remains legible beneath overlays. Loading, error, and action layers
include enough contrast for the older/smaller Android screen shown in the supplied
reference photo.

## Security limitations

Firebase transport and storage protections do not make a directly exposed RTSP
stream end-to-end encrypted. A member who is authorized to play a direct stream
necessarily receives the full endpoint and any embedded credentials on their
device. Masking prevents accidental disclosure in normal UI but cannot prevent a
determined authorized device user from extracting the endpoint.

Direct modem port forwarding also exposes the camera service to Internet traffic.
The feature does not claim to replace a VPN, encrypted tunnel, gateway relay, or
vendor cloud. These are explicit trade-offs of the selected direct-playback
architecture.

The in-repository ESP32 camera implementation currently uses RTP/JPEG over UDP and
a custom bearer authorization header. That implementation is not assumed to work
through a single NAT-forwarded RTSP port or with an off-the-shelf player until it
is validated or adapted. This does not block the confirmed external RTSP streams
that already play through VLC over mobile data.

## Verification strategy

### Automated checks

- Parse zero, one, and multiple room-keyed camera records without affecting rooms,
  nodes, events, or commands.
- Associate each camera only with its exact `roomId`.
- Reject invalid URL schemes and malformed or overlong values.
- Demonstrate that failed validation never calls the repository write operation.
- Demonstrate that a failed Firebase write preserves the previous active record.
- Verify Wi-Fi autoplay, cellular confirmation, connectivity transitions, and
  release-on-leave through the app-level playback state boundary.
- Verify credentials and full URLs are absent from produced messages and log
  payloads.
- Exercise Firebase Rules with member-read, member-write-denied,
  `device_admin`-write, invalid-record, nonexistent-room, and delete cases.

### Device checks

- Validate an unauthenticated ESP32-style URL that is known to be VLC-compatible.
- Validate an EZVIZ-style URL containing username and password.
- Test each URL from Wi-Fi and from cellular data through the public NAT endpoint.
- Verify inline playback, full-screen entry/exit, rotation, background/foreground,
  room switching, link replacement, and connection loss.
- Inspect logcat while using credential-bearing URLs and confirm secrets do not
  appear.
- Check the liquid-glass UI on a compact/older phone in portrait and full-screen
  orientations.

## Acceptance criteria

The feature is complete when an authenticated `device_admin` can open a specific
room, validate and save one working RTSP URL, and every member of that home can
view that stream only in the configured room. Failed replacements preserve the
old configuration. Wi-Fi and cellular playback follow the agreed policy, playback
does not continue after leaving the room, unauthorized writes are rejected by
Firebase, secrets do not appear in normal UI or logs, and the new UI is visually
consistent with the app's liquid-glass design.
