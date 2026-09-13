package com.example.smart_home_mobile_app.camera;

/** UI-facing playback state, independent from LibVLC event constants. */
public enum CameraPlaybackState {
    /** No camera is configured for the room. */
    IDLE,
    /** A metered network requires an explicit user action before any connection opens. */
    WAITING_FOR_CELLULAR_CONFIRMATION,
    /** A session was started but has not produced video output yet. */
    CONNECTING,
    /** The engine reports usable video output. */
    PLAYING,
    /** A terminal failure; only a manual retry leaves this state. */
    ERROR,
    /** Native resources have been released; the controller accepts no further work. */
    RELEASED
}
