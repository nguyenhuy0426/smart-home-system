package com.android.smarthome.mesh;
import static org.junit.Assert.assertEquals;
import org.junit.Test;
public final class MeshSessionStateMachineTest {
 @Test public void pbGattHappyPathIsOrdered(){var s=new MeshSessionStateMachine();assertEquals(MeshSessionStateMachine.Action.START_SCAN,s.start());assertEquals(MeshSessionStateMachine.Action.CONNECT,s.deviceFound());assertEquals(MeshSessionStateMachine.Action.DISCOVER,s.connected(true));assertEquals(MeshSessionStateMachine.Action.REQUEST_MTU,s.servicesDiscovered(true));assertEquals(MeshSessionStateMachine.Action.ENABLE_NOTIFICATIONS,s.mtuReady(true));assertEquals(MeshSessionStateMachine.Action.READY,s.notificationsReady(true));assertEquals(MeshSessionStateMachine.State.READY,s.state());}
 @Test public void failuresBackoffBoundedly(){var s=new MeshSessionStateMachine();s.start();s.deviceFound();assertEquals(MeshSessionStateMachine.Action.SCHEDULE_RETRY,s.connected(false));long generation=s.generation();assertEquals(2000,s.retryDelayMillis());assertEquals(MeshSessionStateMachine.Action.START_SCAN,s.retry(generation));for(int i=0;i<8;i++){s.deviceFound();s.connected(false);generation=s.generation();s.retry(generation);}assertEquals(16000,s.retryDelayMillis());}
 @Test public void stopCancelsStaleRetry(){var s=new MeshSessionStateMachine();s.start();s.deviceFound();s.connected(false);long old=s.generation();s.stop();assertEquals(MeshSessionStateMachine.Action.NONE,s.retry(old));assertEquals(MeshSessionStateMachine.State.STOPPED,s.state());}
 @Test public void callbacksAreIdempotentOutOfOrder(){var s=new MeshSessionStateMachine();assertEquals(MeshSessionStateMachine.Action.NONE,s.connected(true));s.start();assertEquals(MeshSessionStateMachine.Action.NONE,s.notificationsReady(true));}
}
