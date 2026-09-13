package com.example.smart_home_mobile_app.camera;

import org.videolan.libvlc.util.VLCVideoLayout;

/**
 * Player seam between the playback coordinator and the native LibVLC session.
 * Failures are reported with app-owned categories so no LibVLC constant reaches the UI.
 *
 * <p>Implementations must deliver every {@link Listener} callback on the main thread; the
 * coordinator is not synchronized.
 */
public interface RtspPlaybackEngine {

    /** Callbacks are delivered on the main thread and may arrive after a later {@code play}. */
    interface Listener {
        void onVideoOutput();

        void onFailure(Failure failure);

        void onStopped();
    }

    enum Failure {
        CONNECTION,
        NO_VIDEO,
        UNSUPPORTED,
        UNKNOWN
    }

    void setListener(Listener listener);

    void attach(VLCVideoLayout layout);

    void detach();

    /**
     * Starts a session for the given URL. Implementations must never log the URL, and must
     * tolerate being called without an intervening {@link #stop()} by discarding any previous
     * media so no session is leaked.
     */
    void play(String rtspUrl);

    /**
     * Stops the current session. Implementations must deliver exactly one
     * {@link Listener#onStopped()} for each call that had a live session, otherwise the
     * coordinator cannot tell a stale stop from a genuine mid-stream drop.
     */
    void stop();

    void release();
}
