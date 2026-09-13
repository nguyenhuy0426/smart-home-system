package com.example.smart_home_mobile_app.repository;

import com.example.smart_home_mobile_app.data.RtspUrlValidator;
import com.example.smart_home_mobile_app.firebase.RealtimeError;
import com.example.smart_home_mobile_app.firebase.RealtimeGateway;
import com.google.firebase.database.ServerValue;

import java.util.LinkedHashMap;
import java.util.Map;
import java.util.regex.Pattern;

public class RoomCameraRepository {
    public interface Callback {
        /** {@code error} is null on success. */
        void onResult(RealtimeError error);
    }

    private static final Pattern IDENTIFIER = Pattern.compile("[A-Za-z0-9][A-Za-z0-9_.-]{0,127}");

    private final RealtimeGateway gateway;

    public RoomCameraRepository(RealtimeGateway gateway) {
        this.gateway = gateway;
    }

    public void save(String homeId, String roomId, String uid, String rtspUrl, Callback callback) {
        requireIdentifier("homeId", homeId);
        requireIdentifier("roomId", roomId);

        Map<String, Object> payload = new LinkedHashMap<>();
        payload.put("rtspUrl", RtspUrlValidator.validate(rtspUrl));
        payload.put("updatedBy", requireUid(uid));
        payload.put("updatedAtEpochMs", ServerValue.TIMESTAMP);
        gateway.write("homes/" + homeId + "/roomCameras/" + roomId,
                payload, callback::onResult);
    }

    public void delete(String homeId, String roomId, Callback callback) {
        requireIdentifier("homeId", homeId);
        requireIdentifier("roomId", roomId);
        gateway.writeValue("homes/" + homeId + "/roomCameras/" + roomId,
                null, callback::onResult);
    }

    private String requireUid(String uid) {
        requireIdentifier("uid", uid);
        return uid;
    }

    private void requireIdentifier(String name, String value) {
        if (value == null || !IDENTIFIER.matcher(value).matches()) {
            throw new IllegalArgumentException(name + " is invalid");
        }
    }
}
