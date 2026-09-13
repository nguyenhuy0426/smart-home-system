package com.example.smart_home_mobile_app.camera;

/**
 * Pure autoplay decision for a room camera. Wi-Fi and other unmetered transports
 * start on their own; cellular never opens a connection without an explicit user action.
 */
public final class CameraPlaybackPolicy {

    public enum Decision {
        /** Start without user action because the transport is unmetered. */
        AUTOPLAY,
        /** Metered transport with no approval yet; wait for the user. */
        REQUIRE_CONFIRMATION,
        /** Metered transport the user already approved. */
        PLAY,
        /** No usable network; stop and do not retry. */
        STOP_OFFLINE
    }

    private CameraPlaybackPolicy() {
    }

    public static Decision decide(CameraNetworkType network, boolean cellularApproved) {
        if (network == null || network == CameraNetworkType.OFFLINE) {
            return Decision.STOP_OFFLINE;
        }
        if (network == CameraNetworkType.CELLULAR) {
            return cellularApproved ? Decision.PLAY : Decision.REQUIRE_CONFIRMATION;
        }
        return Decision.AUTOPLAY;
    }
}
