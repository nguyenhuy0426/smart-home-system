package com.android.smarthome.mesh;

import com.android.smarthome.security.FaceAssertionCodec;
import java.net.ProtocolException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.HashSet;
import java.util.Set;

/** Strict version-1 codec for company ID 0x02E5 access opcodes. */
public final class MeshVendorCodec {
    public static final int COMPANY_ID = 0x02e5;
    public static final int VERSION = 1;
    public static final int OP_SET_CONFIG = 0x01;
    public static final int OP_STATUS = 0x02;
    public static final int OP_KEYPAD_ACTIVITY = 0x03;
    public static final int OP_ACCESS_STATUS = 0x04;
    public static final int OP_FACE_CHALLENGE_REQUEST = 0x05;
    public static final int OP_FACE_CHALLENGE_RESPONSE = 0x06;
    public static final int OP_FACE_ASSERTION = 0x07;
    public static final int OP_FACE_ASSERTION_RESULT = 0x08;
    public static final int OP_FACE_ENROLLMENT = 0x09;
    public static final int KEYPAD_ACTIVITY_SIZE = 10;
    public static final int ACCESS_STATUS_SIZE = 20;
    public static final int CHALLENGE_REQUEST_SIZE = 9;
    public static final int CHALLENGE_RESPONSE_SIZE = FaceAssertionCodec.CHALLENGE_SIZE;
    public static final int ASSERTION_SIZE = FaceAssertionCodec.ASSERTION_SIZE;
    public static final int ASSERTION_RESULT_SIZE = 19;
    public static final int ENROLLMENT_SIZE = 18;

    private MeshVendorCodec() {}

    public static byte[] encodeSetConfig(String ssid, String pass, String gatewayIp, String nodeId, String roomId, String authKey) {
        String payloadStr = ssid + "\0" + pass + "\0" + gatewayIp + "\0" + nodeId + "\0" + roomId + "\0" + authKey + "\0";
        return payloadStr.getBytes(java.nio.charset.StandardCharsets.UTF_8);
    }

    public static byte[] encodeKeypadActivity(long bootId, long sequence, int flags) {
        return encodeKeypadActivity(new MeshMessages.KeypadActivity(bootId, sequence, flags));
    }
    public static byte[] encodeKeypadActivity(MeshMessages.KeypadActivity value) {
        ByteBuffer output = buffer(KEYPAD_ACTIVITY_SIZE);
        output.put((byte) VERSION); putU32(output, value.bootId); putU32(output, value.sequence);
        output.put((byte) value.flags); return output.array();
    }
    public static MeshMessages.KeypadActivity decodeKeypadActivity(byte[] payload)
            throws ProtocolException {
        ByteBuffer input = exact(payload, KEYPAD_ACTIVITY_SIZE); version(input);
        try { return new MeshMessages.KeypadActivity(getU32(input), getU32(input),
                Byte.toUnsignedInt(input.get())); }
        catch (IllegalArgumentException e) { throw protocol(e.getMessage()); }
    }

    public static byte[] encodeAccessStatus(MeshMessages.AccessStatus value) {
        ByteBuffer output = buffer(ACCESS_STATUS_SIZE);
        output.put((byte) VERSION).put(value.eventId()).put((byte) value.status)
                .put((byte) value.reason).put((byte) value.flags); return output.array();
    }
    public static MeshMessages.AccessStatus decodeAccessStatus(byte[] payload)
            throws ProtocolException {
        ByteBuffer input = exact(payload, ACCESS_STATUS_SIZE); version(input);
        try { return new MeshMessages.AccessStatus(read(input, 16),
                Byte.toUnsignedInt(input.get()), Byte.toUnsignedInt(input.get()),
                Byte.toUnsignedInt(input.get())); }
        catch (IllegalArgumentException e) { throw protocol(e.getMessage()); }
    }

    public static byte[] encodeChallengeRequest(MeshMessages.ChallengeRequest value) {
        ByteBuffer output = buffer(CHALLENGE_REQUEST_SIZE);
        output.put((byte) VERSION); putU32(output, value.bootId); putU32(output, value.sequence);
        return output.array();
    }
    public static MeshMessages.ChallengeRequest decodeChallengeRequest(byte[] payload)
            throws ProtocolException {
        ByteBuffer input = exact(payload, CHALLENGE_REQUEST_SIZE); version(input);
        try { return new MeshMessages.ChallengeRequest(getU32(input), getU32(input)); }
        catch (IllegalArgumentException e) { throw protocol(e.getMessage()); }
    }

    public static byte[] encodeChallengeResponse(FaceAssertionCodec.Challenge value) {
        return FaceAssertionCodec.encodeChallenge(value);
    }
    public static FaceAssertionCodec.Challenge decodeChallengeResponse(byte[] payload)
            throws ProtocolException { return FaceAssertionCodec.decodeChallenge(payload); }
    public static byte[] encodeFaceAssertion(FaceAssertionCodec.Claims claims, byte[] signature) {
        return FaceAssertionCodec.encodeAssertion(claims, signature);
    }
    public static FaceAssertionCodec.Assertion decodeFaceAssertion(byte[] payload)
            throws ProtocolException { return FaceAssertionCodec.decodeAssertion(payload); }

    public static byte[] encodeAssertionResult(MeshMessages.AssertionResult value) {
        ByteBuffer output = buffer(ASSERTION_RESULT_SIZE);
        output.put((byte) VERSION).put(value.nonce()).put((byte) (value.accepted ? 1 : 0))
                .put((byte) value.reason); return output.array();
    }
    public static MeshMessages.AssertionResult decodeAssertionResult(byte[] payload)
            throws ProtocolException {
        ByteBuffer input = exact(payload, ASSERTION_RESULT_SIZE); version(input);
        byte[] nonce = read(input, 16); int accepted = Byte.toUnsignedInt(input.get());
        if (accepted > 1) throw protocol("invalid accepted flag");
        try { return new MeshMessages.AssertionResult(nonce, accepted == 1,
                Byte.toUnsignedInt(input.get())); }
        catch (IllegalArgumentException e) { throw protocol(e.getMessage()); }
    }

    public static byte[] encodeEnrollment(MeshMessages.Enrollment value) {
        return buffer(ENROLLMENT_SIZE).put((byte) VERSION).put((byte) value.action)
                .put(value.requestId()).array();
    }
    public static MeshMessages.Enrollment decodeEnrollment(byte[] payload)
            throws ProtocolException {
        ByteBuffer input = exact(payload, ENROLLMENT_SIZE); version(input);
        try { return new MeshMessages.Enrollment(Byte.toUnsignedInt(input.get()), read(input, 16)); }
        catch (IllegalArgumentException e) { throw protocol(e.getMessage()); }
    }

    public static Object decode(int opcode, byte[] payload) throws ProtocolException {
        switch (opcode) {
            case OP_KEYPAD_ACTIVITY: return decodeKeypadActivity(payload);
            case OP_ACCESS_STATUS: return decodeAccessStatus(payload);
            case OP_FACE_CHALLENGE_REQUEST: return decodeChallengeRequest(payload);
            case OP_FACE_CHALLENGE_RESPONSE: return decodeChallengeResponse(payload);
            case OP_FACE_ASSERTION: return decodeFaceAssertion(payload);
            case OP_FACE_ASSERTION_RESULT: return decodeAssertionResult(payload);
            case OP_FACE_ENROLLMENT: return decodeEnrollment(payload);
            default: throw protocol("unknown opcode");
        }
    }

    /** Fixed-capacity duplicate filter keyed only by non-secret boot ID and sequence. */
    public static final class EventDedupe {
        private final long[] ring;
        private final Set<Long> values;
        private int next;
        public EventDedupe(int capacity) {
            if (capacity <= 0 || capacity > 64) throw new IllegalArgumentException("capacity");
            ring = new long[capacity]; values = new HashSet<>(capacity * 2);
        }
        public synchronized boolean accept(long bootId, long sequence) {
            MeshMessages.requireU32(bootId, "bootId");
            MeshMessages.requireU32(sequence, "sequence");
            long key = (bootId << 32) | sequence;
            if (values.contains(key)) return false;
            if (values.size() == ring.length) values.remove(ring[next]);
            ring[next] = key; values.add(key); next = (next + 1) % ring.length;
            return true;
        }
    }

    private static ByteBuffer buffer(int size) {
        return ByteBuffer.allocate(size).order(ByteOrder.BIG_ENDIAN);
    }
    private static ByteBuffer exact(byte[] value, int size) throws ProtocolException {
        if (value == null || value.length != size) throw protocol("invalid length");
        return ByteBuffer.wrap(value).order(ByteOrder.BIG_ENDIAN);
    }
    private static void version(ByteBuffer input) throws ProtocolException {
        if (Byte.toUnsignedInt(input.get()) != VERSION) throw protocol("unknown version");
    }
    private static void putU32(ByteBuffer output, long value) {
        MeshMessages.requireU32(value, "u32"); output.putInt((int) value);
    }
    private static long getU32(ByteBuffer input) { return Integer.toUnsignedLong(input.getInt()); }
    private static byte[] read(ByteBuffer input, int size) {
        byte[] value = new byte[size]; input.get(value); return value;
    }
    private static ProtocolException protocol(String message) {
        return new ProtocolException(message == null ? "invalid payload" : message);
    }
}
