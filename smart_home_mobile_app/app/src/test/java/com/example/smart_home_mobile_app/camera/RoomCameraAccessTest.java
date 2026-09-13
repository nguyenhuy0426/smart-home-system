package com.example.smart_home_mobile_app.camera;

import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import org.junit.Test;

public class RoomCameraAccessTest {

    @Test
    public void onlyDeviceAdminCanConfigureCamera() {
        assertTrue(RoomCameraAccess.canConfigure("device_admin"));
        assertFalse(RoomCameraAccess.canConfigure("home_member"));
        assertFalse(RoomCameraAccess.canConfigure("access_admin"));
        assertFalse(RoomCameraAccess.canConfigure("gateway_service"));
        assertFalse(RoomCameraAccess.canConfigure(null));
    }
}
