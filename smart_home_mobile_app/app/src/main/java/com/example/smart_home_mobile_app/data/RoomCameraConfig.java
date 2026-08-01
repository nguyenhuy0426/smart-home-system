package com.example.smart_home_mobile_app.data;

public final class RoomCameraConfig {
    public final String roomId;
    public final String rtspUrl;
    public final String updatedBy;
    public final long updatedAtEpochMs;

    public RoomCameraConfig(String roomId, String rtspUrl,
                            String updatedBy, long updatedAtEpochMs) {
        this.roomId = roomId;
        this.rtspUrl = rtspUrl;
        this.updatedBy = updatedBy;
        this.updatedAtEpochMs = updatedAtEpochMs;
    }
}
