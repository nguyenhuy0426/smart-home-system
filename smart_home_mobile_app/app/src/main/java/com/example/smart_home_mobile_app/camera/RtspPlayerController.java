package com.example.smart_home_mobile_app.camera;

import com.example.smart_home_mobile_app.data.RoomCameraConfig;

import org.videolan.libvlc.util.VLCVideoLayout;

/**
 * Lifecycle boundary around a single RTSP playback session.
 *
 * <p>The coordinator owns exactly one {@link RtspPlaybackEngine}, applies the network policy,
 * and exposes app-level state. The RTSP URL is kept private: it reaches the engine only and
 * never appears in a listener message, an exception, or {@code toString()}.
 */
public final class RtspPlayerController implements RtspPlaybackEngine.Listener {

    /** Fixed, secret-free messages surfaced with {@link CameraPlaybackState#ERROR}. */
    private static final String OFFLINE_MESSAGE = "Không có kết nối mạng";
    private static final String CONNECTION_LOST_MESSAGE = "Mất kết nối tới camera";
    private static final String CONNECTION_FAILED_MESSAGE = "Không thể kết nối tới camera";
    private static final String NO_VIDEO_MESSAGE = "Camera không trả về hình ảnh";
    private static final String UNSUPPORTED_MESSAGE = "Định dạng camera không được hỗ trợ";
    private static final String UNKNOWN_FAILURE_MESSAGE = "Không thể phát camera";

    public interface Listener {
        void onPlaybackStateChanged(CameraPlaybackState state, String message);
    }

    private final RtspPlaybackEngine engine;
    private final Listener listener;

    private String rtspUrl;
    private String roomId;
    private CameraNetworkType network = CameraNetworkType.OFFLINE;
    private CameraPlaybackState state = CameraPlaybackState.IDLE;
    private String message;
    private boolean cellularApproved;
    private boolean sessionActive;
    private boolean stopRequested;
    private boolean released;

    public RtspPlayerController(RtspPlaybackEngine engine, Listener listener) {
        if (engine == null) {
            throw new IllegalArgumentException("engine is required");
        }
        this.engine = engine;
        this.listener = listener;
        engine.setListener(this);
    }

    public CameraPlaybackState state() {
        return state;
    }

    /** Fixed message for the current state, or {@code null} when the UI supplies its own copy. */
    public String message() {
        return message;
    }

    /** Applies the given camera and connectivity, restarting only when the stream actually changes. */
    public void show(RoomCameraConfig config, CameraNetworkType network) {
        if (released) {
            return;
        }
        this.network = network;
        String url = config == null ? null : config.rtspUrl;
        if (url == null || url.trim().isEmpty()) {
            stopPlayback();
            rtspUrl = null;
            roomId = null;
            cellularApproved = false;
            setState(CameraPlaybackState.IDLE, null);
            return;
        }
        boolean sameStream = url.equals(rtspUrl) && equalValues(config.roomId, roomId);
        rtspUrl = url;
        roomId = config.roomId;
        if (!sameStream) {
            cellularApproved = false;
            stopPlayback();
        }
        applyPolicy();
    }

    public void onNetworkChanged(CameraNetworkType network) {
        if (released || network == this.network) {
            return;
        }
        CameraNetworkType previous = this.network;
        this.network = network;
        if (network == CameraNetworkType.CELLULAR && previous != CameraNetworkType.CELLULAR) {
            // A metered transport always needs a fresh, explicit approval.
            cellularApproved = false;
        }
        if (rtspUrl == null) {
            return;
        }
        applyPolicy();
    }

    public void confirmCellularPlayback() {
        if (released || rtspUrl == null
                || state != CameraPlaybackState.WAITING_FOR_CELLULAR_CONFIRMATION) {
            return;
        }
        cellularApproved = true;
        applyPolicy();
    }

    /** Manual retry. Nothing in this class retries on its own. */
    public void retry() {
        if (released || rtspUrl == null) {
            return;
        }
        applyPolicy();
    }

    public void attach(VLCVideoLayout layout) {
        if (released) {
            return;
        }
        engine.attach(layout);
    }

    public void detach() {
        if (released) {
            return;
        }
        engine.detach();
    }

    /** Releases the native session. Safe to call repeatedly. */
    public void release() {
        if (released) {
            return;
        }
        released = true;
        sessionActive = false;
        state = CameraPlaybackState.RELEASED;
        message = null;
        engine.release();
    }

    @Override
    public void onVideoOutput() {
        if (released || rtspUrl == null) {
            return;
        }
        setState(CameraPlaybackState.PLAYING, null);
    }

    @Override
    public void onFailure(RtspPlaybackEngine.Failure failure) {
        if (released) {
            return;
        }
        sessionActive = false;
        setState(CameraPlaybackState.ERROR, messageFor(failure));
    }

    @Override
    public void onStopped() {
        if (released) {
            return;
        }
        if (stopRequested) {
            stopRequested = false;
            return;
        }
        sessionActive = false;
        if (state == CameraPlaybackState.CONNECTING || state == CameraPlaybackState.PLAYING) {
            setState(CameraPlaybackState.ERROR, CONNECTION_LOST_MESSAGE);
        }
    }

    private void applyPolicy() {
        switch (CameraPlaybackPolicy.decide(network, cellularApproved)) {
            case AUTOPLAY:
            case PLAY:
                startPlayback();
                break;
            case REQUIRE_CONFIRMATION:
                stopPlayback();
                setState(CameraPlaybackState.WAITING_FOR_CELLULAR_CONFIRMATION, null);
                break;
            case STOP_OFFLINE:
            default:
                stopPlayback();
                setState(CameraPlaybackState.ERROR, OFFLINE_MESSAGE);
                break;
        }
    }

    private void startPlayback() {
        if (rtspUrl == null || sessionActive) {
            return;
        }
        sessionActive = true;
        stopRequested = false;
        setState(CameraPlaybackState.CONNECTING, null);
        engine.play(rtspUrl);
    }

    private void stopPlayback() {
        if (!sessionActive) {
            return;
        }
        sessionActive = false;
        stopRequested = true;
        engine.stop();
    }

    private void setState(CameraPlaybackState next, String nextMessage) {
        if (state == next && equalValues(message, nextMessage)) {
            return;
        }
        state = next;
        message = nextMessage;
        if (listener != null) {
            listener.onPlaybackStateChanged(state, message);
        }
    }

    private static String messageFor(RtspPlaybackEngine.Failure failure) {
        if (failure == null) {
            return UNKNOWN_FAILURE_MESSAGE;
        }
        switch (failure) {
            case CONNECTION:
                return CONNECTION_FAILED_MESSAGE;
            case NO_VIDEO:
                return NO_VIDEO_MESSAGE;
            case UNSUPPORTED:
                return UNSUPPORTED_MESSAGE;
            case UNKNOWN:
            default:
                return UNKNOWN_FAILURE_MESSAGE;
        }
    }

    private static boolean equalValues(String left, String right) {
        return left == null ? right == null : left.equals(right);
    }
}
