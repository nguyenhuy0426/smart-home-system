package com.example.smart_home_mobile_app.camera;

/** Authorization policy for changing a room's camera configuration. */
public final class RoomCameraAccess {
    private RoomCameraAccess() {
    }

    public static boolean canConfigure(String role) {
        return "device_admin".equals(role);
    }
}
