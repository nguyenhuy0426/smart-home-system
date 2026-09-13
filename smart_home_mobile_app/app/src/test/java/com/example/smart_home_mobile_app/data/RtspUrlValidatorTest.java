package com.example.smart_home_mobile_app.data;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.fail;

import org.junit.Test;

public class RtspUrlValidatorTest {

    @Test
    public void acceptsAnonymousRtspUrl() {
        assertEquals("rtsp://203.0.113.8:8554/live",
                RtspUrlValidator.validate("  rtsp://203.0.113.8:8554/live  "));
    }

    @Test
    public void normalizesOnlyMixedCaseSchemeToLowercase() {
        assertEquals("rtsp://User:SeCrEt@Cam.Example:8554/Live?Token=AbC",
                RtspUrlValidator.validate(
                        "  RTSP://User:SeCrEt@Cam.Example:8554/Live?Token=AbC  "));
    }

    @Test
    public void leavesLowercaseCredentialUrlUnchanged() {
        assertEquals("rtsp://admin:secret@example.test:554/Streaming/Channels/101",
                RtspUrlValidator.validate(
                        "rtsp://admin:secret@example.test:554/Streaming/Channels/101"));
    }

    @Test
    public void rejectsNonRtspMalformedAndOverlongUrlsWithoutEchoingSecret() {
        assertRejected("http://admin:secret@example.test/live");
        assertRejected("rtsp://");
        assertRejected("rtsp://host/" + repeat('x', 2048));
    }

    private static void assertRejected(String raw) {
        try {
            RtspUrlValidator.validate(raw);
            fail("Expected invalid RTSP URL");
        } catch (IllegalArgumentException error) {
            assertEquals("Link RTSP không hợp lệ", error.getMessage());
            assertFalse(error.getMessage().contains("secret"));
        }
    }

    private static String repeat(char value, int count) {
        return String.valueOf(value).repeat(count);
    }
}
