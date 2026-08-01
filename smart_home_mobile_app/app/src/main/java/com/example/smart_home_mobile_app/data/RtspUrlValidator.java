package com.example.smart_home_mobile_app.data;

import java.net.URI;
import java.net.URISyntaxException;

public final class RtspUrlValidator {
    private static final String INVALID_URL_MESSAGE = "Link RTSP không hợp lệ";
    private static final int MAX_URL_LENGTH = 2048;

    private RtspUrlValidator() {
    }

    public static String validate(String raw) {
        if (raw == null) throw invalidUrl();
        String trimmed = raw.trim();
        if (trimmed.isEmpty() || raw.length() > MAX_URL_LENGTH) throw invalidUrl();

        try {
            URI uri = new URI(trimmed);
            if (uri.getScheme() == null || !"rtsp".equalsIgnoreCase(uri.getScheme())
                    || uri.getHost() == null || uri.getHost().trim().isEmpty()) {
                throw invalidUrl();
            }
            return "rtsp" + trimmed.substring(uri.getScheme().length());
        } catch (URISyntaxException error) {
            throw invalidUrl();
        }
    }

    private static IllegalArgumentException invalidUrl() {
        return new IllegalArgumentException(INVALID_URL_MESSAGE);
    }
}
