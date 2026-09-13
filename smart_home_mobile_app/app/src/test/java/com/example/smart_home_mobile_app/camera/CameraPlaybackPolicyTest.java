package com.example.smart_home_mobile_app.camera;

import static com.example.smart_home_mobile_app.camera.CameraNetworkType.CELLULAR;
import static com.example.smart_home_mobile_app.camera.CameraNetworkType.OFFLINE;
import static com.example.smart_home_mobile_app.camera.CameraNetworkType.OTHER;
import static com.example.smart_home_mobile_app.camera.CameraNetworkType.WIFI;
import static com.example.smart_home_mobile_app.camera.CameraPlaybackPolicy.Decision.AUTOPLAY;
import static com.example.smart_home_mobile_app.camera.CameraPlaybackPolicy.Decision.PLAY;
import static com.example.smart_home_mobile_app.camera.CameraPlaybackPolicy.Decision.REQUIRE_CONFIRMATION;
import static com.example.smart_home_mobile_app.camera.CameraPlaybackPolicy.Decision.STOP_OFFLINE;
import static org.junit.Assert.assertEquals;

import org.junit.Test;

public class CameraPlaybackPolicyTest {

    @Test
    public void wifiAutoplaysCellularWaitsAndOfflineStops() {
        assertEquals(AUTOPLAY, CameraPlaybackPolicy.decide(WIFI, false));
        assertEquals(REQUIRE_CONFIRMATION, CameraPlaybackPolicy.decide(CELLULAR, false));
        assertEquals(PLAY, CameraPlaybackPolicy.decide(CELLULAR, true));
        assertEquals(STOP_OFFLINE, CameraPlaybackPolicy.decide(OFFLINE, true));
    }

    @Test
    public void cellularApprovalNeverChangesUnmeteredDecisions() {
        assertEquals(AUTOPLAY, CameraPlaybackPolicy.decide(WIFI, true));
        assertEquals(AUTOPLAY, CameraPlaybackPolicy.decide(OTHER, false));
        assertEquals(AUTOPLAY, CameraPlaybackPolicy.decide(OTHER, true));
        assertEquals(STOP_OFFLINE, CameraPlaybackPolicy.decide(OFFLINE, false));
    }

    @Test
    public void unknownNetworkIsTreatedAsOffline() {
        assertEquals(STOP_OFFLINE, CameraPlaybackPolicy.decide(null, false));
        assertEquals(STOP_OFFLINE, CameraPlaybackPolicy.decide(null, true));
    }
}
