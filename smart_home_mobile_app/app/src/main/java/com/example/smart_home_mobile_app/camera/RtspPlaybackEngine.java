package com.example.smart_home_mobile_app.camera;

import org.videolan.libvlc.util.VLCVideoLayout;

/**
 * Player seam between the playback coordinator and the native LibVLC session.
 * Failures are reported with app-owned categories so no LibVLC constant reaches the UI.
 */
public interface RtspPlaybackEngine {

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

    /** Starts a session for the given URL. Implementations must never log the URL. */
    void play(String rtspUrl);

    void stop();

    void release();
}
