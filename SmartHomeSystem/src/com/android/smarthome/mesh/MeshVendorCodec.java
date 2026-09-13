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
    public static final int OP_RELAY_CTRL = 0x04;
    public static final int OP_KEYPAD_CMD = 0x05;
    public static final int OP_FACE_CHALLENGE_RESPONSE = 0x06;
    public static final int OP_FACE_ASSERTION = 0x07;
    public static final int OP_FACE_ASSERTION_RESULT = 0x08;
    public static final int OP_FACE_ENROLLMENT = 0x09;
    /** RESERVED, unused: no node registers a handler for 0x0a and nothing sends it. */
    public static final int OP_KEYPAD_ALT = 0x0a;
    // 0x0b and 0x0c were moved out of 0x04/0x05, which they used to share with
    // OP_RELAY_CTRL and OP_KEYPAD_CMD. The firmware dispatches on the opcode alone,
    // so a face challenge sent as 0x05 was parsed as a keypad command string.
    public static final int OP_ACCESS_STATUS = 0x0b;
    public static final int OP_FACE_CHALLENGE_REQUEST = 0x0c;
    public static final int KEYPAD_ACTIVITY_SIZE = 10;
    public static final int ACCESS_STATUS_SIZE = 20;
    public static final int CHALLENGE_REQUEST_SIZE = 9;
    public static final int CHALLENGE_RESPONSE_SIZE = FaceAssertionCodec.CHALLENGE_SIZE;
    public static final int ASSERTION_SIZE = FaceAssertionCodec.ASSERTION_SIZE;
    public static final int ASSERTION_RESULT_SIZE = 19;
    public static final int ENROLLMENT_SIZE = 18;

    /**
     * One-byte payload of OP_STATUS when it answers an OP_SET_CONFIG.
     *
     * Mirrors MESH_VND_CFG_STATUS_* in mesh_vendor_opcodes.h. Change both together.
     * Unlike the other opcodes this payload carries no version byte -- the firmware
     * has always sent a bare status octet, and the node reboots right after it.
     */
    public static final int SET_CONFIG_STATUS_SIZE = 1;
    public static final int SET_CONFIG_STATUS_OK = 0x00;
    public static final int SET_CONFIG_STATUS_BAD_VERSION = 0x01;
    public static final int SET_CONFIG_STATUS_NOT_PAIRING = 0x02;
    public static final int SET_CONFIG_STATUS_DECRYPT_FAILED = 0x03;
    public static final int SET_CONFIG_STATUS_BAD_CONTENT = 0x04;
    public static final int SET_CONFIG_STATUS_STORAGE_FAILED = 0x05;

    /** Human-readable reason for a {@code SET_CONFIG_STATUS_*} code, in Vietnamese. */
    public static String describeSetConfigStatus(int code) {
        switch (code) {
            case SET_CONFIG_STATUS_OK: return "Node đã lưu cấu hình và đang khởi động lại";
            case SET_CONFIG_STATUS_BAD_VERSION: return "Node từ chối: sai phiên bản gói cấu hình";
            case SET_CONFIG_STATUS_NOT_PAIRING: return "Node từ chối: cửa sổ ghép nối đã đóng";
            case SET_CONFIG_STATUS_DECRYPT_FAILED:
                return "Node từ chối: không giải mã được (mã QR không khớp với node này)";
            case SET_CONFIG_STATUS_BAD_CONTENT: return "Node từ chối: nội dung cấu hình không hợp lệ";
            case SET_CONFIG_STATUS_STORAGE_FAILED: return "Node không ghi được cấu hình vào NVS";
            default: return "Node trả về mã trạng thái lạ (0x" + Integer.toHexString(code) + ")";
        }
    }

    private MeshVendorCodec() {}

    /**
     * Seals an OP_SET_CONFIG payload. There is no plaintext encoder on purpose: the
     * mesh AppKey is shared by every node, so an unsealed payload would expose the
     * Wi-Fi password to every other node on the network. The firmware rejects any
     * OP_SET_CONFIG whose first byte is not the sealed version marker 0x02.
     *
     * {@code nodeUuid} must be the node's real 16-byte Mesh device UUID -- it is both
     * the HKDF salt and the GCM AAD, and the node reproduces it from its own dev_uuid.
     */
    public static byte[] encodeSealedSetConfig(byte[] oobSecret, byte[] nodeUuid, char[] ssid, char[] pass, String gatewayIp, String nodeId, String roomId, String authKey) {
        byte[] key = MeshConfigSealer.INSTANCE.deriveKey(oobSecret, nodeUuid);
        try {
            return MeshConfigSealer.INSTANCE.sealConfig(key, nodeUuid, ssid, pass, gatewayIp, nodeId, roomId, authKey);
        } finally {
            java.util.Arrays.fill(key, (byte) 0);
        }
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
    /**
     * Decodes the bare status octet the node sends after an OP_SET_CONFIG.
     *
     * This used to fall through to {@code decode()}'s default branch and be rejected as
     * an "unknown opcode", which turned the node's own success acknowledgement into a
     * provisioning error and aborted the pairing attempt.
     */
    public static MeshMessages.SetConfigStatus decodeSetConfigStatus(byte[] payload)
            throws ProtocolException {
        ByteBuffer input = exact(payload, SET_CONFIG_STATUS_SIZE);
        return new MeshMessages.SetConfigStatus(Byte.toUnsignedInt(input.get()));
    }

    public static MeshMessages.Enrollment decodeEnrollment(byte[] payload)
            throws ProtocolException {
        ByteBuffer input = exact(payload, ENROLLMENT_SIZE); version(input);
        try { return new MeshMessages.Enrollment(Byte.toUnsignedInt(input.get()), read(input, 16)); }
        catch (IllegalArgumentException e) { throw protocol(e.getMessage()); }
    }

    public static Object decode(int opcode, byte[] payload) throws ProtocolException {
        switch (opcode) {
            case OP_STATUS: return decodeSetConfigStatus(payload);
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
