package com.android.smarthome.security;

import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import org.junit.Test;

public final class GatewaySecurityPolicyTest {
    @Test
    public void deviceManagement_allowsOnlyAdministrativeRoles() {
        assertTrue(GatewaySecurityPolicy.canManageDevices("owner"));
        assertTrue(GatewaySecurityPolicy.canManageDevices("device_admin"));
        assertTrue(GatewaySecurityPolicy.canManageDevices("gateway_service"));
        assertFalse(GatewaySecurityPolicy.canManageDevices("access_admin"));
        assertFalse(GatewaySecurityPolicy.canManageDevices("home_member"));
        assertFalse(GatewaySecurityPolicy.canManageDevices(""));
        assertFalse(GatewaySecurityPolicy.canManageDevices(null));
    }

    @Test
    public void accessControl_doesNotGrantDeviceAdminDoorAccess() {
        assertTrue(GatewaySecurityPolicy.canControlAccess("owner"));
        assertTrue(GatewaySecurityPolicy.canControlAccess("access_admin"));
        assertTrue(GatewaySecurityPolicy.canControlAccess("gateway_service"));
        assertFalse(GatewaySecurityPolicy.canControlAccess("device_admin"));
        assertFalse(GatewaySecurityPolicy.canControlAccess("home_member"));
    }
}
