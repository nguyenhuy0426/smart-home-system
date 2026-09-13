package com.example.smart_home_mobile_app.camera;

/** Normalized connectivity state the camera playback policy reasons about. */
public enum CameraNetworkType {
    /** No validated network, or a network without verified internet capability. */
    OFFLINE,
    /** A validated Wi-Fi transport. */
    WIFI,
    /** A validated cellular transport, treated as metered. */
    CELLULAR,
    /** Any other validated transport, such as Ethernet. */
    OTHER
}
