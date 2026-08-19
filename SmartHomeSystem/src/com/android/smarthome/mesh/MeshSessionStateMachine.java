package com.android.smarthome.mesh;

/** Pure serialized PB-GATT/proxy connection policy with bounded backoff. */
public final class MeshSessionStateMachine {
    public enum State { STOPPED, SCANNING, CONNECTING, DISCOVERING, MTU, NOTIFICATIONS, READY, BACKOFF }
    public enum Action { NONE, START_SCAN, CONNECT, DISCOVER, REQUEST_MTU, ENABLE_NOTIFICATIONS, READY, DISCONNECT, SCHEDULE_RETRY }
    private State state=State.STOPPED; private int failures; private long generation;
    public synchronized State state(){return state;}
    public synchronized long generation(){return generation;}
    public synchronized long retryDelayMillis(){return Math.min(16_000L,1_000L<<Math.min(failures,4));}
    public synchronized Action start(){if(state!=State.STOPPED)return Action.NONE;generation++;state=State.SCANNING;return Action.START_SCAN;}
    public synchronized Action deviceFound(){if(state!=State.SCANNING)return Action.NONE;state=State.CONNECTING;return Action.CONNECT;}
    public synchronized Action connected(boolean success){if(state!=State.CONNECTING)return Action.NONE;if(!success)return fail();state=State.DISCOVERING;return Action.DISCOVER;}
    public synchronized Action servicesDiscovered(boolean success){if(state!=State.DISCOVERING)return Action.NONE;if(!success)return fail();state=State.MTU;return Action.REQUEST_MTU;}
    public synchronized Action mtuReady(boolean success){if(state!=State.MTU)return Action.NONE;if(!success)return fail();state=State.NOTIFICATIONS;return Action.ENABLE_NOTIFICATIONS;}
    public synchronized Action notificationsReady(boolean success){if(state!=State.NOTIFICATIONS)return Action.NONE;if(!success)return fail();state=State.READY;failures=0;return Action.READY;}
    public synchronized Action linkLost(){return state==State.STOPPED?Action.NONE:fail();}
    public synchronized Action retry(long expectedGeneration){if(state!=State.BACKOFF||generation!=expectedGeneration)return Action.NONE;state=State.SCANNING;return Action.START_SCAN;}
    public synchronized Action stop(){generation++;state=State.STOPPED;return Action.DISCONNECT;}
    private Action fail(){failures=Math.min(failures+1,5);state=State.BACKOFF;return Action.SCHEDULE_RETRY;}
}
