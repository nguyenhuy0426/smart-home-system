package com.android.smarthome.camera;

/** Serialized, platform-free policy deciding when Camera2 resources may exist. */
public final class CameraLifecyclePolicy {
    public enum State { CLOSED, OPENING, STREAMING, CLOSING }
    public enum Action { NONE, OPEN, CLOSE }
    public enum OpenReason { HOME, MESH_WAKE }

    public static final class Inputs {
        public final boolean homeVisible;
        public final boolean displayInteractive;
        public final boolean surfaceReady;
        public final boolean permissionGranted;
        public final long nowMillis;
        public final long meshWakeDeadlineMillis;
        public final OpenReason reason;

        public Inputs(boolean homeVisible, boolean displayInteractive,
                boolean surfaceReady, boolean permissionGranted, long nowMillis,
                long meshWakeDeadlineMillis) {
            this(homeVisible, displayInteractive, surfaceReady, permissionGranted,
                    nowMillis, meshWakeDeadlineMillis, OpenReason.HOME);
        }

        public Inputs(boolean homeVisible, boolean displayInteractive,
                boolean surfaceReady, boolean permissionGranted, long nowMillis,
                long meshWakeDeadlineMillis, OpenReason reason) {
            if (nowMillis < 0 || meshWakeDeadlineMillis < 0 || reason == null) {
                throw new IllegalArgumentException("invalid lifecycle inputs");
            }
            this.homeVisible = homeVisible;
            this.displayInteractive = displayInteractive;
            this.surfaceReady = surfaceReady;
            this.permissionGranted = permissionGranted;
            this.nowMillis = nowMillis;
            this.meshWakeDeadlineMillis = meshWakeDeadlineMillis;
            this.reason = reason;
        }

        boolean wantsCamera() {
            if (!homeVisible || !displayInteractive || !surfaceReady || !permissionGranted) {
                return false;
            }
            return reason == OpenReason.HOME || nowMillis < meshWakeDeadlineMillis;
        }
    }

    private State state = State.CLOSED;

    public synchronized State state() { return state; }

    public synchronized Action evaluate(Inputs inputs) {
        boolean desired = inputs.wantsCamera();
        if (desired && state == State.CLOSED) {
            state = State.OPENING;
            return Action.OPEN;
        }
        if (!desired && (state == State.OPENING || state == State.STREAMING)) {
            state = State.CLOSING;
            return Action.CLOSE;
        }
        return Action.NONE;
    }

    public synchronized void onOpened() {
        if (state == State.OPENING) state = State.STREAMING;
    }

    public synchronized void onClosed() { state = State.CLOSED; }

    public synchronized void onOpenFailed() { state = State.CLOSED; }
}
