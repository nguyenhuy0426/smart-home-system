package com.example.smart_home_mobile_app.data;

import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

public final class HomeSnapshot {
    public final HomeSummary home;
    public final List<RoomSummary> rooms;
    public final List<NodeSummary> nodes;
    public final List<AccessEvent> accessEvents;
    public final List<DetectionEvent> detectionEvents;
    public final List<CommandRequest> commandRequests;
    public final Map<String, RoomCameraConfig> roomCameras;

    public HomeSnapshot(HomeSummary home, List<RoomSummary> rooms, List<NodeSummary> nodes,
                        List<AccessEvent> accessEvents, List<DetectionEvent> detectionEvents,
                        List<CommandRequest> commandRequests) {
        this(home, rooms, nodes, accessEvents, detectionEvents, commandRequests,
                Collections.<String, RoomCameraConfig>emptyMap());
    }

    public HomeSnapshot(HomeSummary home, List<RoomSummary> rooms, List<NodeSummary> nodes,
                        List<AccessEvent> accessEvents, List<DetectionEvent> detectionEvents,
                        List<CommandRequest> commandRequests,
                        Map<String, RoomCameraConfig> roomCameras) {
        this.home = home;
        this.rooms = rooms;
        this.nodes = nodes;
        this.accessEvents = accessEvents;
        this.detectionEvents = detectionEvents;
        this.commandRequests = commandRequests;
        this.roomCameras = Collections.unmodifiableMap(new LinkedHashMap<>(roomCameras));
    }

    public RoomCameraConfig cameraForRoom(String roomId) {
        return roomId == null ? null : roomCameras.get(roomId);
    }
}
