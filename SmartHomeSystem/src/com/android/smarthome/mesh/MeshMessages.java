package com.android.smarthome.mesh;

import java.util.Arrays;
import java.util.Objects;

/** Immutable value types for the local access vendor model. */
public final class MeshMessages {
    private MeshMessages() {}

    public static final class KeypadActivity {
        public final long bootId;
        public final long sequence;
        public final int flags;

        public KeypadActivity(long bootId, long sequence, int flags) {
            requireU32(bootId, "bootId"); requireU32(sequence, "sequence");
            if ((flags & ~1) != 0) throw new IllegalArgumentException("flags");
            this.bootId = bootId; this.sequence = sequence; this.flags = flags;
        }

        @Override public boolean equals(Object other) {
            if (!(other instanceof KeypadActivity)) return false;
            KeypadActivity value = (KeypadActivity) other;
            return bootId == value.bootId && sequence == value.sequence && flags == value.flags;
        }
        @Override public int hashCode() { return Objects.hash(bootId, sequence, flags); }
    }

    public static final class AccessStatus {
        private final byte[] eventId;
        public final int status;
        public final int reason;
        public final int flags;

        public AccessStatus(byte[] eventId, int status, int reason, int flags) {
            requireToken(eventId, "eventId");
            if (status < 0 || status > 3 || reason < 0 || reason > 2
                    || (flags & ~3) != 0) throw new IllegalArgumentException("status fields");
            this.eventId = eventId.clone(); this.status = status;
            this.reason = reason; this.flags = flags;
        }
        public byte[] eventId() { return eventId.clone(); }
        @Override public boolean equals(Object other) {
            if (!(other instanceof AccessStatus)) return false;
            AccessStatus value = (AccessStatus) other;
            return status == value.status && reason == value.reason && flags == value.flags
                    && Arrays.equals(eventId, value.eventId);
        }
        @Override public int hashCode() {
            return Objects.hash(Arrays.hashCode(eventId), status, reason, flags);
        }
    }

    public static final class ChallengeRequest {
        public final long bootId;
        public final long sequence;
        public ChallengeRequest(long bootId, long sequence) {
            requireU32(bootId, "bootId"); requireU32(sequence, "sequence");
            this.bootId = bootId; this.sequence = sequence;
        }
        @Override public boolean equals(Object other) {
            if (!(other instanceof ChallengeRequest)) return false;
            ChallengeRequest value = (ChallengeRequest) other;
            return bootId == value.bootId && sequence == value.sequence;
        }
        @Override public int hashCode() { return Objects.hash(bootId, sequence); }
    }

    public static final class AssertionResult {
        private final byte[] nonce;
        public final boolean accepted;
        public final int reason;
        public AssertionResult(byte[] nonce, boolean accepted, int reason) {
            requireToken(nonce, "nonce");
            if (reason < 0 || reason > 7) throw new IllegalArgumentException("reason");
            this.nonce = nonce.clone(); this.accepted = accepted; this.reason = reason;
        }
        public byte[] nonce() { return nonce.clone(); }
        @Override public boolean equals(Object other) {
            if (!(other instanceof AssertionResult)) return false;
            AssertionResult value = (AssertionResult) other;
            return accepted == value.accepted && reason == value.reason
                    && Arrays.equals(nonce, value.nonce);
        }
        @Override public int hashCode() {
            return Objects.hash(Arrays.hashCode(nonce), accepted, reason);
        }
    }

    public static final class Enrollment {
        public static final int ACTION_START = 0;
        public static final int ACTION_ACCEPTED = 1;
        public static final int ACTION_DENIED = 2;
        public static final int ACTION_CANCEL = 3;
        private final byte[] requestId;
        public final int action;
        public Enrollment(int action, byte[] requestId) {
            requireToken(requestId, "requestId");
            if (action < ACTION_START || action > ACTION_CANCEL) {
                throw new IllegalArgumentException("action");
            }
            this.action = action; this.requestId = requestId.clone();
        }
        public byte[] requestId() { return requestId.clone(); }
        @Override public boolean equals(Object other) {
            if (!(other instanceof Enrollment)) return false;
            Enrollment value = (Enrollment) other;
            return action == value.action && Arrays.equals(requestId, value.requestId);
        }
        @Override public int hashCode() {
            return Objects.hash(action, Arrays.hashCode(requestId));
        }
    }

    /**
     * The one-octet result the node returns after an OP_SET_CONFIG. The codes mirror
     * MESH_VND_CFG_STATUS_* in the firmware's mesh_vendor_opcodes.h; keep them in sync.
     */
    public static final class SetConfigStatus {
        public final int code;

        public SetConfigStatus(int code) {
            if (code < 0 || code > 0xff) throw new IllegalArgumentException("code");
            this.code = code;
        }

        public boolean isOk() { return code == MeshVendorCodec.SET_CONFIG_STATUS_OK; }

        @Override public boolean equals(Object other) {
            if (!(other instanceof SetConfigStatus)) return false;
            return code == ((SetConfigStatus) other).code;
        }
        @Override public int hashCode() { return Objects.hash(code); }
        @Override public String toString() {
            return "SetConfigStatus{0x" + Integer.toHexString(code) + "}";
        }
    }

    static void requireU32(long value, String name) {
        if (value <= 0 || value > 0xffffffffL) throw new IllegalArgumentException(name);
    }

    static void requireToken(byte[] value, String name) {
        if (value == null || value.length != 16) throw new IllegalArgumentException(name);
        int combined = 0; for (byte item : value) combined |= item;
        if (combined == 0) throw new IllegalArgumentException(name + " is zero");
    }
}
