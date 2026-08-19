package com.android.smarthome.face;

/** Five-landmark center-turn-return challenge bound to one track. */
public final class HeadTurnChallenge {
    public enum Direction { LEFT, RIGHT }
    public enum Result { WAITING, PASSED, DENIED, EXPIRED }
    private enum Phase { CENTER, TURN, RETURN, TERMINAL }

    private final Direction direction;
    private final long timeoutMillis;
    private final double centerThreshold;
    private final double turnThreshold;
    private Phase phase = Phase.CENTER;
    private Result result = Result.WAITING;
    private long trackId;
    private long startedAt = -1;

    public HeadTurnChallenge(Direction direction, long timeoutMillis,
            double centerThreshold, double turnThreshold) {
        if (direction == null || timeoutMillis <= 0 || centerThreshold <= 0
                || turnThreshold <= centerThreshold) throw new IllegalArgumentException("challenge");
        this.direction = direction; this.timeoutMillis = timeoutMillis;
        this.centerThreshold = centerThreshold; this.turnThreshold = turnThreshold;
    }

    public synchronized Result observe(long observedTrackId, double[] landmarks,
            long nowMillis) {
        if (observedTrackId <= 0 || landmarks == null || landmarks.length != 10
                || nowMillis < 0) throw new IllegalArgumentException("observation");
        if (phase == Phase.TERMINAL) return result;
        if (startedAt < 0) { startedAt = nowMillis; trackId = observedTrackId; }
        if (trackId != observedTrackId) return terminal(Result.DENIED);
        if (nowMillis - startedAt > timeoutMillis) return terminal(Result.EXPIRED);
        double eyeDistance = Math.abs(landmarks[2] - landmarks[0]);
        if (eyeDistance < 1.0) return terminal(Result.DENIED);
        double yaw = (landmarks[4] - ((landmarks[0] + landmarks[2]) / 2.0)) / eyeDistance;
        if (phase == Phase.CENTER && Math.abs(yaw) <= centerThreshold) phase = Phase.TURN;
        else if (phase == Phase.TURN && ((direction == Direction.LEFT && yaw <= -turnThreshold)
                || (direction == Direction.RIGHT && yaw >= turnThreshold))) phase = Phase.RETURN;
        else if (phase == Phase.RETURN && Math.abs(yaw) <= centerThreshold) {
            return terminal(Result.PASSED);
        }
        return Result.WAITING;
    }

    private Result terminal(Result value) { phase = Phase.TERMINAL; result = value; return value; }
}
