package com.example.smart_home_mobile_app.camera;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertTrue;

import com.example.smart_home_mobile_app.data.RoomCameraConfig;

import org.junit.Before;
import org.junit.Test;
import org.videolan.libvlc.util.VLCVideoLayout;

import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Deque;
import java.util.List;

public class RtspPlayerControllerTest {

    private static final String SECRET_URL = "rtsp://admin:secret@cam.example:554/live";

    private final RoomCameraConfig config =
            new RoomCameraConfig("living", SECRET_URL, "admin_1", 42L);

    private FakeEngine engine;
    private RecordingListener listener;
    private RtspPlayerController controller;

    @Before
    public void setUp() {
        engine = new FakeEngine();
        listener = new RecordingListener();
        controller = new RtspPlayerController(engine, listener);
    }

    @Test
    public void wifiPlaysAndCellularTransitionRequiresNewConfirmation() {
        controller.show(config, CameraNetworkType.WIFI);
        assertEquals(1, engine.playCount);
        assertEquals(SECRET_URL, engine.lastUrl);
        assertEquals(CameraPlaybackState.CONNECTING, controller.state());

        engine.emitVideoOutput();
        assertEquals(CameraPlaybackState.PLAYING, controller.state());

        controller.onNetworkChanged(CameraNetworkType.CELLULAR);
        assertEquals(1, engine.stopCount);
        assertEquals(CameraPlaybackState.WAITING_FOR_CELLULAR_CONFIRMATION, controller.state());
        engine.pump();

        controller.confirmCellularPlayback();
        assertEquals(2, engine.playCount);
        assertEquals(CameraPlaybackState.CONNECTING, controller.state());

        controller.release();
        assertEquals(1, engine.releaseCount);
        assertEquals(CameraPlaybackState.RELEASED, controller.state());
    }

    @Test
    public void cellularConfirmationIsClearedWhenLeavingAndReenteringCellular() {
        controller.show(config, CameraNetworkType.CELLULAR);
        assertEquals(0, engine.playCount);
        assertEquals(CameraPlaybackState.WAITING_FOR_CELLULAR_CONFIRMATION, controller.state());

        controller.confirmCellularPlayback();
        assertEquals(1, engine.playCount);

        controller.onNetworkChanged(CameraNetworkType.WIFI);
        assertEquals(CameraPlaybackState.CONNECTING, controller.state());

        controller.onNetworkChanged(CameraNetworkType.CELLULAR);
        assertEquals(CameraPlaybackState.WAITING_FOR_CELLULAR_CONFIRMATION, controller.state());
        assertEquals(1, engine.playCount);
    }

    /** A room re-render that passes current connectivity must not bypass the cellular gate. */
    @Test
    public void showOnCellularAfterApprovalElsewhereRequiresNewConfirmation() {
        controller.show(config, CameraNetworkType.CELLULAR);
        controller.confirmCellularPlayback();
        assertEquals(1, engine.playCount);
        engine.emitVideoOutput();

        controller.onNetworkChanged(CameraNetworkType.WIFI);
        controller.show(config, CameraNetworkType.CELLULAR);

        assertEquals(CameraPlaybackState.WAITING_FOR_CELLULAR_CONFIRMATION, controller.state());
        assertEquals(1, engine.playCount);
        assertEquals(1, engine.stopCount);
    }

    @Test
    public void offlineStopsPlaybackWithoutRetrying() {
        controller.show(config, CameraNetworkType.WIFI);
        engine.emitVideoOutput();

        controller.onNetworkChanged(CameraNetworkType.OFFLINE);

        assertEquals(CameraPlaybackState.ERROR, controller.state());
        assertEquals(1, engine.stopCount);
        assertEquals(1, engine.playCount);
    }

    @Test
    public void retryIsManualAfterFailure() {
        controller.show(config, CameraNetworkType.WIFI);
        engine.emitFailure(RtspPlaybackEngine.Failure.CONNECTION);

        assertEquals(CameraPlaybackState.ERROR, controller.state());
        assertEquals(1, engine.playCount);
        assertNotNull(controller.message());

        controller.retry();
        assertEquals(2, engine.playCount);
        assertEquals(CameraPlaybackState.CONNECTING, controller.state());
        // A failure is not proof of teardown, so the engine is reclaimed before replaying.
        assertEquals(1, engine.stopCount);
    }

    @Test
    public void policyStopAfterFailureStillReleasesTheEngineSession() {
        controller.show(config, CameraNetworkType.WIFI);
        engine.emitFailure(RtspPlaybackEngine.Failure.NO_VIDEO);
        controller.onNetworkChanged(CameraNetworkType.CELLULAR);

        assertEquals(1, engine.stopCount);
        assertEquals(CameraPlaybackState.WAITING_FOR_CELLULAR_CONFIRMATION, controller.state());

        controller.retry();
        assertEquals(CameraPlaybackState.WAITING_FOR_CELLULAR_CONFIRMATION, controller.state());
        assertEquals(1, engine.playCount);
    }

    @Test
    public void showWithoutCameraStaysIdle() {
        controller.show(null, CameraNetworkType.WIFI);

        assertEquals(CameraPlaybackState.IDLE, controller.state());
        assertEquals(0, engine.playCount);

        controller.confirmCellularPlayback();
        controller.retry();
        assertEquals(0, engine.playCount);
        assertEquals(CameraPlaybackState.IDLE, controller.state());
    }

    @Test
    public void removingTheCameraStopsTheLiveSession() {
        controller.show(config, CameraNetworkType.WIFI);
        engine.emitVideoOutput();

        controller.show(null, CameraNetworkType.WIFI);

        assertEquals(CameraPlaybackState.IDLE, controller.state());
        assertEquals(1, engine.stopCount);
    }

    @Test
    public void blankUrlIsTreatedAsNoCamera() {
        controller.show(new RoomCameraConfig("living", "   ", "admin_1", 42L),
                CameraNetworkType.WIFI);

        assertEquals(CameraPlaybackState.IDLE, controller.state());
        assertEquals(0, engine.playCount);
    }

    @Test
    public void replacingTheCameraRestartsExactlyOneSession() {
        controller.show(config, CameraNetworkType.WIFI);
        engine.emitVideoOutput();

        RoomCameraConfig replacement =
                new RoomCameraConfig("living", "rtsp://cam.example/second", "admin_1", 43L);
        controller.show(replacement, CameraNetworkType.WIFI);

        assertEquals(2, engine.playCount);
        assertEquals("rtsp://cam.example/second", engine.lastUrl);
        assertEquals(1, engine.stopCount);
        assertEquals(0, engine.releaseCount);
    }

    @Test
    public void unchangedCameraDoesNotRestartPlayback() {
        controller.show(config, CameraNetworkType.WIFI);
        engine.emitVideoOutput();

        controller.show(new RoomCameraConfig("living", SECRET_URL, "admin_1", 99L),
                CameraNetworkType.WIFI);

        assertEquals(1, engine.playCount);
        assertEquals(CameraPlaybackState.PLAYING, controller.state());
    }

    /** LibVLC posts events, so a stop acknowledgement can land after the next session started. */
    @Test
    public void staleStoppedFromThePreviousSessionDoesNotFailTheNewOne() {
        controller.show(config, CameraNetworkType.WIFI);
        engine.emitVideoOutput();
        controller.onNetworkChanged(CameraNetworkType.CELLULAR);
        controller.confirmCellularPlayback();
        assertEquals(2, engine.playCount);

        engine.pump();

        assertEquals(CameraPlaybackState.CONNECTING, controller.state());
        // The new session is still owned, so a later policy stop reaches the engine.
        controller.onNetworkChanged(CameraNetworkType.OFFLINE);
        assertEquals(2, engine.stopCount);
    }

    @Test
    public void staleVideoOutputAfterStopDoesNotBypassCellularConfirmation() {
        controller.show(config, CameraNetworkType.WIFI);
        controller.onNetworkChanged(CameraNetworkType.CELLULAR);
        assertEquals(CameraPlaybackState.WAITING_FOR_CELLULAR_CONFIRMATION, controller.state());

        engine.emitVideoOutput();

        assertEquals(CameraPlaybackState.WAITING_FOR_CELLULAR_CONFIRMATION, controller.state());
        assertEquals(1, engine.playCount);

        controller.confirmCellularPlayback();
        assertEquals(2, engine.playCount);
    }

    @Test
    public void staleFailureAfterStopDoesNotOverrideTheCurrentState() {
        controller.show(config, CameraNetworkType.WIFI);
        controller.onNetworkChanged(CameraNetworkType.CELLULAR);

        engine.emitFailure(RtspPlaybackEngine.Failure.CONNECTION);

        assertEquals(CameraPlaybackState.WAITING_FOR_CELLULAR_CONFIRMATION, controller.state());
    }

    @Test
    public void unsolicitedStopDuringPlaybackIsReportedAsAFailure() {
        controller.show(config, CameraNetworkType.WIFI);
        engine.emitVideoOutput();

        engine.emitStopped();

        assertEquals(CameraPlaybackState.ERROR, controller.state());
        assertEquals("Không thể phát camera", controller.message());
    }

    @Test
    public void failureMessagesMatchTheApprovedCatalog() {
        controller.show(config, CameraNetworkType.WIFI);

        engine.emitFailure(RtspPlaybackEngine.Failure.CONNECTION);
        assertEquals("Không thể kết nối camera", controller.message());

        controller.retry();
        engine.emitFailure(RtspPlaybackEngine.Failure.NO_VIDEO);
        assertEquals("Camera không trả về hình ảnh", controller.message());

        controller.retry();
        engine.emitFailure(RtspPlaybackEngine.Failure.UNSUPPORTED);
        assertEquals("Định dạng camera chưa được hỗ trợ", controller.message());

        controller.retry();
        engine.emitFailure(RtspPlaybackEngine.Failure.UNKNOWN);
        assertEquals("Không thể phát camera", controller.message());

        controller.retry();
        engine.emitFailure(null);
        assertEquals("Không thể phát camera", controller.message());
    }

    @Test
    public void offlineReportsTheApprovedOfflineMessage() {
        controller.show(config, CameraNetworkType.OFFLINE);

        assertEquals(CameraPlaybackState.ERROR, controller.state());
        assertEquals("Không có kết nối mạng", controller.message());
    }

    @Test
    public void releaseIsIdempotentAndIgnoresLateEngineEvents() {
        controller.show(config, CameraNetworkType.WIFI);

        controller.release();
        controller.release();
        engine.emitVideoOutput();

        assertEquals(1, engine.releaseCount);
        assertEquals(CameraPlaybackState.RELEASED, controller.state());
    }

    @Test
    public void surfaceAttachmentIsDelegatedToTheSingleEngine() {
        controller.show(config, CameraNetworkType.WIFI);

        controller.attach(null);
        controller.detach();

        assertEquals(1, engine.attachCount);
        assertEquals(1, engine.detachCount);

        controller.release();
        controller.attach(null);
        assertEquals(1, engine.attachCount);
    }

    @Test
    public void noTransitionMessageContainsTheRtspUrl() {
        controller.show(config, CameraNetworkType.WIFI);
        engine.emitFailure(RtspPlaybackEngine.Failure.CONNECTION);
        controller.retry();
        engine.pump();
        engine.emitFailure(RtspPlaybackEngine.Failure.NO_VIDEO);
        controller.retry();
        engine.pump();
        engine.emitFailure(RtspPlaybackEngine.Failure.UNSUPPORTED);
        controller.retry();
        engine.pump();
        engine.emitFailure(RtspPlaybackEngine.Failure.UNKNOWN);
        controller.onNetworkChanged(CameraNetworkType.CELLULAR);
        engine.pump();
        controller.confirmCellularPlayback();
        engine.emitStopped();
        controller.onNetworkChanged(CameraNetworkType.OFFLINE);

        assertFalse(listener.messages.isEmpty());
        for (String message : listener.messages) {
            if (message == null) {
                continue;
            }
            assertFalse(message.contains(SECRET_URL));
            assertFalse(message.contains("secret"));
            assertFalse(message.contains("rtsp://"));
        }
        assertTrue(listener.states.contains(CameraPlaybackState.ERROR));
    }

    private static final class RecordingListener implements RtspPlayerController.Listener {
        final List<CameraPlaybackState> states = new ArrayList<>();
        final List<String> messages = new ArrayList<>();

        @Override
        public void onPlaybackStateChanged(CameraPlaybackState state, String message) {
            states.add(state);
            messages.add(message);
        }
    }

    /**
     * Models LibVLC's asynchronous teardown: {@code stop()} only queues its acknowledgement,
     * which the test releases with {@link #pump()}. A synchronous fake would hide every
     * stale-event ordering the controller has to survive.
     */
    private static final class FakeEngine implements RtspPlaybackEngine {
        int playCount;
        int stopCount;
        int releaseCount;
        int attachCount;
        int detachCount;
        String lastUrl;

        private final Deque<Runnable> posted = new ArrayDeque<>();
        private Listener listener;

        @Override
        public void setListener(Listener listener) {
            this.listener = listener;
        }

        @Override
        public void attach(VLCVideoLayout layout) {
            attachCount++;
        }

        @Override
        public void detach() {
            detachCount++;
        }

        @Override
        public void play(String rtspUrl) {
            playCount++;
            lastUrl = rtspUrl;
        }

        @Override
        public void stop() {
            stopCount++;
            posted.add(this::emitStopped);
        }

        @Override
        public void release() {
            releaseCount++;
        }

        /** Delivers every queued engine event, as the main-thread looper eventually would. */
        void pump() {
            while (!posted.isEmpty()) {
                posted.poll().run();
            }
        }

        void emitVideoOutput() {
            listener.onVideoOutput();
        }

        void emitFailure(Failure failure) {
            listener.onFailure(failure);
        }

        void emitStopped() {
            listener.onStopped();
        }
    }
}
