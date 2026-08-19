package com.android.smarthome.camera;

import static org.junit.Assert.assertEquals;
import org.junit.Test;

public final class CameraLifecyclePolicyTest {
    private static CameraLifecyclePolicy.Inputs ready(long now, long wakeDeadline) {
        return new CameraLifecyclePolicy.Inputs(true, true, true, true, now, wakeDeadline);
    }

    @Test
    public void homeAndInteractiveOpensIdempotently() {
        CameraLifecyclePolicy policy = new CameraLifecyclePolicy();
        assertEquals(CameraLifecyclePolicy.Action.OPEN, policy.evaluate(ready(100, 0)));
        assertEquals(CameraLifecyclePolicy.Action.NONE, policy.evaluate(ready(100, 0)));
        policy.onOpened();
        assertEquals(CameraLifecyclePolicy.State.STREAMING, policy.state());
        assertEquals(CameraLifecyclePolicy.Action.NONE, policy.evaluate(ready(101, 0)));
    }

    @Test
    public void leavingHomeOrScreenOffCloses() {
        CameraLifecyclePolicy policy = new CameraLifecyclePolicy();
        policy.evaluate(ready(100, 0)); policy.onOpened();
        assertEquals(CameraLifecyclePolicy.Action.CLOSE, policy.evaluate(
                new CameraLifecyclePolicy.Inputs(false, true, true, true, 101, 200)));
        policy.onClosed();
        assertEquals(CameraLifecyclePolicy.State.CLOSED, policy.state());

        policy.evaluate(ready(102, 0)); policy.onOpened();
        assertEquals(CameraLifecyclePolicy.Action.CLOSE, policy.evaluate(
                new CameraLifecyclePolicy.Inputs(true, false, true, true, 103, 200)));
    }

    @Test
    public void permissionAndSurfaceFailClosedAndWakeExpires() {
        CameraLifecyclePolicy policy = new CameraLifecyclePolicy();
        assertEquals(CameraLifecyclePolicy.Action.NONE, policy.evaluate(
                new CameraLifecyclePolicy.Inputs(true, true, false, true, 100, 0)));
        assertEquals(CameraLifecyclePolicy.Action.NONE, policy.evaluate(
                new CameraLifecyclePolicy.Inputs(true, true, true, false, 100, 0)));
        assertEquals(CameraLifecyclePolicy.Action.OPEN, policy.evaluate(ready(100, 110)));
        policy.onOpened();
        assertEquals(CameraLifecyclePolicy.Action.CLOSE, policy.evaluate(
                new CameraLifecyclePolicy.Inputs(true, true, true, true, 111, 110,
                        CameraLifecyclePolicy.OpenReason.MESH_WAKE)));
    }

    @Test
    public void staleCallbacksCannotReopenAfterCloseRequest() {
        CameraLifecyclePolicy policy = new CameraLifecyclePolicy();
        policy.evaluate(ready(1, 0));
        policy.evaluate(new CameraLifecyclePolicy.Inputs(false, true, true, true, 2, 0));
        policy.onOpened();
        assertEquals(CameraLifecyclePolicy.State.CLOSING, policy.state());
        policy.onClosed();
        assertEquals(CameraLifecyclePolicy.State.CLOSED, policy.state());
    }
}
