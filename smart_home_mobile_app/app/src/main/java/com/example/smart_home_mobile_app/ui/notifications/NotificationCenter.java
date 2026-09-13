package com.example.smart_home_mobile_app.ui.notifications;

import android.content.Context;

import com.example.smart_home_mobile_app.R;
import com.example.smart_home_mobile_app.data.CommandRequest;
import com.example.smart_home_mobile_app.data.HomeSnapshot;
import com.example.smart_home_mobile_app.data.MetricReading;
import com.example.smart_home_mobile_app.data.NodeSummary;
import com.example.smart_home_mobile_app.data.RoomSummary;
import com.example.smart_home_mobile_app.data.TelemetryReading;

import java.text.NumberFormat;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

public final class NotificationCenter {
    /*
     * Ngưỡng mặc định phía ứng dụng. Khi backend cung cấp cấu hình ngưỡng theo
     * từng nhà/thiết bị, thay các giá trị này bằng cấu hình trong HomeSnapshot.
     */
    private static final List<MetricRule> SENSOR_RULES = Arrays.asList(
            new MetricRule("temperature", 10.0, 35.0, "°C"),
            new MetricRule("humidity", 30.0, 80.0, "%"),
            new MetricRule("smoke", null, 50.0, "ppm"),
            new MetricRule("pm25", null, 35.0, "µg/m³")
    );

    private NotificationCenter() {
    }

    /**
     * All user-facing strings used when composing notifications, resolved from
     * resources. Kept as a plain holder so the JVM tests can build notifications
     * without an Android Context (they use {@link #defaults()}).
     */
    public static final class Labels {
        public final String actorUnknown;
        public final String actorYou;
        public final String actorMemberFormat;
        public final String deviceFallback;
        public final String commandTitleFormat;
        public final String commandDescriptionFormat;
        public final String alertTitleFormat;
        public final String alertDescriptionFormat;
        public final String thresholdLowFormat;
        public final String thresholdHighFormat;
        public final String actionUnknown;
        public final String actionToggle;
        public final String actionSetMode;
        public final String actionSetIntensity;
        public final String actionUnlock;
        public final String actionOpenDoor;
        public final String actionLock;
        public final String statusUnknown;
        public final String statusPending;
        public final String statusAccepted;
        public final String statusCompleted;
        public final String statusRejected;
        public final String statusFailed;
        public final String metricTemperature;
        public final String metricHumidity;
        public final String metricSmoke;
        public final String metricPm25;

        private Labels(String actorUnknown, String actorYou, String actorMemberFormat,
                       String deviceFallback, String commandTitleFormat,
                       String commandDescriptionFormat, String alertTitleFormat,
                       String alertDescriptionFormat, String thresholdLowFormat,
                       String thresholdHighFormat, String actionUnknown, String actionToggle,
                       String actionSetMode, String actionSetIntensity, String actionUnlock,
                       String actionOpenDoor, String actionLock, String statusUnknown,
                       String statusPending, String statusAccepted, String statusCompleted,
                       String statusRejected, String statusFailed, String metricTemperature,
                       String metricHumidity, String metricSmoke, String metricPm25) {
            this.actorUnknown = actorUnknown;
            this.actorYou = actorYou;
            this.actorMemberFormat = actorMemberFormat;
            this.deviceFallback = deviceFallback;
            this.commandTitleFormat = commandTitleFormat;
            this.commandDescriptionFormat = commandDescriptionFormat;
            this.alertTitleFormat = alertTitleFormat;
            this.alertDescriptionFormat = alertDescriptionFormat;
            this.thresholdLowFormat = thresholdLowFormat;
            this.thresholdHighFormat = thresholdHighFormat;
            this.actionUnknown = actionUnknown;
            this.actionToggle = actionToggle;
            this.actionSetMode = actionSetMode;
            this.actionSetIntensity = actionSetIntensity;
            this.actionUnlock = actionUnlock;
            this.actionOpenDoor = actionOpenDoor;
            this.actionLock = actionLock;
            this.statusUnknown = statusUnknown;
            this.statusPending = statusPending;
            this.statusAccepted = statusAccepted;
            this.statusCompleted = statusCompleted;
            this.statusRejected = statusRejected;
            this.statusFailed = statusFailed;
            this.metricTemperature = metricTemperature;
            this.metricHumidity = metricHumidity;
            this.metricSmoke = metricSmoke;
            this.metricPm25 = metricPm25;
        }

        /** Strings resolved from the app resources (use this in production paths). */
        public static Labels from(Context context) {
            return new Labels(
                    context.getString(R.string.notif_actor_unknown),
                    context.getString(R.string.notif_actor_you),
                    context.getString(R.string.notif_actor_member),
                    context.getString(R.string.notif_device_fallback),
                    context.getString(R.string.notif_command_title),
                    context.getString(R.string.notif_command_description),
                    context.getString(R.string.notif_alert_title),
                    context.getString(R.string.notif_alert_description),
                    context.getString(R.string.notif_threshold_low),
                    context.getString(R.string.notif_threshold_high),
                    context.getString(R.string.notif_action_unknown),
                    context.getString(R.string.notif_action_toggle),
                    context.getString(R.string.notif_action_set_mode),
                    context.getString(R.string.notif_action_set_intensity),
                    context.getString(R.string.notif_action_unlock),
                    context.getString(R.string.notif_action_open_door),
                    context.getString(R.string.notif_action_lock),
                    context.getString(R.string.notif_status_unknown),
                    context.getString(R.string.notif_status_pending),
                    context.getString(R.string.notif_status_accepted),
                    context.getString(R.string.notif_status_completed),
                    context.getString(R.string.notif_status_rejected),
                    context.getString(R.string.notif_status_failed),
                    context.getString(R.string.notif_metric_temperature),
                    context.getString(R.string.notif_metric_humidity),
                    context.getString(R.string.notif_metric_smoke),
                    context.getString(R.string.notif_metric_pm25));
        }

        /** Vietnamese defaults used when no Context is available (JVM tests). */
        static Labels defaults() {
            return new Labels(
                    "Không rõ người điều khiển",
                    "Bạn",
                    "Thành viên %1$s",
                    "thiết bị",
                    "Điều khiển %1$s",
                    "%1$s đã gửi lệnh %2$s • %3$s",
                    "Cảnh báo %1$s",
                    "%1$s ghi nhận %2$s %3$s, %4$s",
                    "thấp hơn ngưỡng %1$s %2$s",
                    "vượt ngưỡng %1$s %2$s",
                    "không xác định",
                    "bật/tắt",
                    "đổi chế độ",
                    "điều chỉnh mức",
                    "mở khóa",
                    "mở cửa",
                    "khóa cửa",
                    "Không rõ trạng thái",
                    "Đang chờ xử lý",
                    "Đã chấp nhận",
                    "Đã thực hiện",
                    "Đã từ chối",
                    "Thực hiện thất bại",
                    "nhiệt độ",
                    "độ ẩm",
                    "khói",
                    "bụi mịn PM2.5");
        }
    }

    public static List<NotificationItem> build(HomeSnapshot snapshot, String currentUid,
                                               String currentEmail) {
        return build(snapshot, currentUid, currentEmail, Labels.defaults());
    }

    public static List<NotificationItem> build(HomeSnapshot snapshot, String currentUid,
                                               String currentEmail, Labels labels) {
        List<NotificationItem> result = new ArrayList<>();
        if (snapshot == null) return result;

        Map<String, NodeSummary> nodesById = new HashMap<>();
        for (NodeSummary node : snapshot.nodes) {
            nodesById.put(node.nodeId, node);
        }

        Map<String, String> roomLabels = new HashMap<>();
        for (RoomSummary room : snapshot.rooms) {
            roomLabels.put(room.roomId, room.label);
        }

        for (CommandRequest command : snapshot.commandRequests) {
            NodeSummary node = nodesById.get(command.targetNodeId);
            String nodeLabel = node == null || node.label.trim().isEmpty()
                    ? command.targetNodeId
                    : node.label;
            if (nodeLabel == null || nodeLabel.trim().isEmpty()) {
                nodeLabel = labels.deviceFallback;
            }

            String actor = actorLabel(command.requestedBy, currentUid, currentEmail, labels);
            String description = String.format(Locale.ROOT, labels.commandDescriptionFormat,
                    actor, actionLabel(command.commandType, labels),
                    statusLabel(command.status, labels));
            result.add(new NotificationItem(
                    "command:" + command.requestId,
                    NotificationItem.Kind.COMMAND,
                    String.format(Locale.ROOT, labels.commandTitleFormat, nodeLabel),
                    description,
                    command.createdAtEpochMs));
        }

        for (NodeSummary node : snapshot.nodes) {
            addSensorAlerts(result, node, roomLabels.get(node.roomId), labels);
        }

        Collections.sort(result, (left, right) -> {
            int byTime = Long.compare(right.timestampEpochMs, left.timestampEpochMs);
            return byTime != 0 ? byTime : left.id.compareTo(right.id);
        });
        return result;
    }

    private static void addSensorAlerts(List<NotificationItem> result, NodeSummary node,
                                        String roomLabel, Labels labels) {
        List<TelemetryReading> readings = new ArrayList<>(node.readings);
        Collections.sort(readings,
                (left, right) -> Long.compare(left.timestampEpochMs(), right.timestampEpochMs()));

        Map<String, String> previousBreachByMetric = new HashMap<>();
        for (TelemetryReading telemetry : readings) {
            for (MetricRule rule : SENSOR_RULES) {
                MetricReading metric = telemetry.metrics.get(rule.key);
                if (metric == null || !metric.isValid()) continue;

                String breach = rule.breach(metric.value);
                String previousBreach = previousBreachByMetric.get(rule.key);
                if (breach != null && !breach.equals(previousBreach)) {
                    String location = roomLabel == null || roomLabel.trim().isEmpty()
                            ? node.label
                            : node.label + " • " + roomLabel;
                    result.add(new NotificationItem(
                            "sensor:" + node.nodeId + ":" + rule.key + ":" + telemetry.readingId,
                            NotificationItem.Kind.SENSOR_ALERT,
                            String.format(Locale.ROOT, labels.alertTitleFormat,
                                    metricLabel(rule.key, labels)),
                            String.format(Locale.ROOT, labels.alertDescriptionFormat,
                                    location, formatNumber(metric.value), rule.unit,
                                    rule.thresholdMessage(breach, labels)),
                            telemetry.timestampEpochMs()));
                }

                if (breach == null) {
                    previousBreachByMetric.remove(rule.key);
                } else {
                    previousBreachByMetric.put(rule.key, breach);
                }
            }
        }
    }

    private static String metricLabel(String key, Labels labels) {
        switch (key) {
            case "temperature": return labels.metricTemperature;
            case "humidity": return labels.metricHumidity;
            case "smoke": return labels.metricSmoke;
            case "pm25": return labels.metricPm25;
            default: return key;
        }
    }

    private static String actorLabel(String requestedBy, String currentUid, String currentEmail,
                                     Labels labels) {
        if (requestedBy == null || requestedBy.trim().isEmpty()) {
            return labels.actorUnknown;
        }
        if (requestedBy.equals(currentUid)) {
            return currentEmail == null || currentEmail.trim().isEmpty()
                    ? labels.actorYou
                    : currentEmail.trim();
        }
        return String.format(Locale.ROOT, labels.actorMemberFormat,
                shortenIdentifier(requestedBy));
    }

    private static String shortenIdentifier(String value) {
        if (value.length() <= 16) return value;
        return value.substring(0, 8) + "…" + value.substring(value.length() - 4);
    }

    private static String actionLabel(String action, Labels labels) {
        if (action == null) return labels.actionUnknown;
        switch (action) {
            case "toggle":
                return labels.actionToggle;
            case "set_mode":
                return labels.actionSetMode;
            case "set_intensity":
                return labels.actionSetIntensity;
            case "unlock":
                return labels.actionUnlock;
            case "open_door":
                return labels.actionOpenDoor;
            case "lock":
                return labels.actionLock;
            default:
                return action.replace('_', ' ');
        }
    }

    private static String statusLabel(String status, Labels labels) {
        if (status == null) return labels.statusUnknown;
        switch (status.toLowerCase(Locale.ROOT)) {
            case "pending":
                return labels.statusPending;
            case "accepted":
            case "approved":
                return labels.statusAccepted;
            case "completed":
            case "success":
                return labels.statusCompleted;
            case "rejected":
            case "denied":
                return labels.statusRejected;
            case "failed":
            case "error":
                return labels.statusFailed;
            default:
                return status;
        }
    }

    private static String formatNumber(double value) {
        NumberFormat formatter = NumberFormat.getNumberInstance(new Locale("vi", "VN"));
        formatter.setMaximumFractionDigits(1);
        formatter.setMinimumFractionDigits(0);
        return formatter.format(value);
    }

    private static final class MetricRule {
        final String key;
        final Double min;
        final Double max;
        final String unit;

        MetricRule(String key, Double min, Double max, String unit) {
            this.key = key;
            this.min = min;
            this.max = max;
            this.unit = unit;
        }

        String breach(double value) {
            if (min != null && value < min) return "low";
            if (max != null && value > max) return "high";
            return null;
        }

        String thresholdMessage(String breach, Labels labels) {
            if ("low".equals(breach)) {
                return String.format(Locale.ROOT, labels.thresholdLowFormat,
                        formatNumber(min), unit);
            }
            return String.format(Locale.ROOT, labels.thresholdHighFormat,
                    formatNumber(max), unit);
        }
    }
}
