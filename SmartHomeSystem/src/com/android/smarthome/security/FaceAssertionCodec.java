package com.android.smarthome.security;

import java.net.ProtocolException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.Arrays;
import java.util.Objects;

/** Exact, allocation-bounded version-1 Face Assertion wire codec. */
public final class FaceAssertionCodec {
    public static final int VERSION = 1;
    public static final int NONCE_SIZE = 16;
    public static final int KEY_ID_SIZE = 8;
    public static final int MODEL_HASH_SIZE = 32;
    public static final int SIGNATURE_SIZE = 64;
    public static final int CHALLENGE_SIZE = 35;
    public static final int CLAIMS_SIZE = 79;
    public static final int ASSERTION_SIZE = 143;
    public static final int MAX_LIFETIME_SECONDS = 10;
    public static final int DECISION_GRANT = 1;
    public static final int DECISION_DENY = 2;
    public static final int EVIDENCE_IDENTITY = 1;
    public static final int EVIDENCE_PAD = 2;
    public static final int EVIDENCE_HEAD_TURN = 4;
    public static final int EVIDENCE_CONSENSUS = 8;
    public static final int EVIDENCE_ALL = 15;

    private FaceAssertionCodec() {}

    public static final class Challenge {
        public final int nodeAddress;
        public final long bootId;
        public final long sequence;
        public final long issuedAtSeconds;
        public final long expiresAtSeconds;
        private final byte[] nonce;

        public Challenge(int nodeAddress, long bootId, long sequence,
                long issuedAtSeconds, long expiresAtSeconds, byte[] nonce) {
            validateCommon(nodeAddress, bootId, sequence, issuedAtSeconds,
                    expiresAtSeconds, nonce);
            this.nodeAddress = nodeAddress;
            this.bootId = bootId;
            this.sequence = sequence;
            this.issuedAtSeconds = issuedAtSeconds;
            this.expiresAtSeconds = expiresAtSeconds;
            this.nonce = nonce.clone();
        }

        public byte[] nonce() { return nonce.clone(); }

        @Override public boolean equals(Object other) {
            if (!(other instanceof Challenge)) return false;
            Challenge value = (Challenge) other;
            return nodeAddress == value.nodeAddress && bootId == value.bootId
                    && sequence == value.sequence && issuedAtSeconds == value.issuedAtSeconds
                    && expiresAtSeconds == value.expiresAtSeconds
                    && Arrays.equals(nonce, value.nonce);
        }

        @Override public int hashCode() {
            return Objects.hash(nodeAddress, bootId, sequence, issuedAtSeconds,
                    expiresAtSeconds, Arrays.hashCode(nonce));
        }
    }

    public static final class Claims {
        private final byte[] keyId;
        public final int nodeAddress;
        public final long bootId;
        public final long sequence;
        public final long issuedAtSeconds;
        public final long expiresAtSeconds;
        public final int decision;
        public final int evidenceFlags;
        public final int policyVersion;
        private final byte[] modelSetHash;
        private final byte[] nonce;

        public Claims(byte[] keyId, int nodeAddress, long bootId, long sequence,
                long issuedAtSeconds, long expiresAtSeconds, int decision,
                int evidenceFlags, int policyVersion, byte[] modelSetHash,
                byte[] nonce) {
            requireBytes(keyId, KEY_ID_SIZE, "keyId");
            requireNonzero(keyId, "keyId");
            validateCommon(nodeAddress, bootId, sequence, issuedAtSeconds,
                    expiresAtSeconds, nonce);
            if (decision != DECISION_GRANT && decision != DECISION_DENY) {
                throw new IllegalArgumentException("invalid decision");
            }
            if ((evidenceFlags & ~EVIDENCE_ALL) != 0
                    || (decision == DECISION_GRANT && evidenceFlags != EVIDENCE_ALL)) {
                throw new IllegalArgumentException("invalid evidence flags");
            }
            if (policyVersion <= 0 || policyVersion > 0xffff) {
                throw new IllegalArgumentException("invalid policyVersion");
            }
            requireBytes(modelSetHash, MODEL_HASH_SIZE, "modelSetHash");
            requireNonzero(modelSetHash, "modelSetHash");
            this.keyId = keyId.clone();
            this.nodeAddress = nodeAddress;
            this.bootId = bootId;
            this.sequence = sequence;
            this.issuedAtSeconds = issuedAtSeconds;
            this.expiresAtSeconds = expiresAtSeconds;
            this.decision = decision;
            this.evidenceFlags = evidenceFlags;
            this.policyVersion = policyVersion;
            this.modelSetHash = modelSetHash.clone();
            this.nonce = nonce.clone();
        }

        public byte[] keyId() { return keyId.clone(); }
        public byte[] modelSetHash() { return modelSetHash.clone(); }
        public byte[] nonce() { return nonce.clone(); }

        @Override public boolean equals(Object other) {
            if (!(other instanceof Claims)) return false;
            Claims value = (Claims) other;
            return nodeAddress == value.nodeAddress && bootId == value.bootId
                    && sequence == value.sequence && issuedAtSeconds == value.issuedAtSeconds
                    && expiresAtSeconds == value.expiresAtSeconds
                    && decision == value.decision && evidenceFlags == value.evidenceFlags
                    && policyVersion == value.policyVersion
                    && Arrays.equals(keyId, value.keyId)
                    && Arrays.equals(modelSetHash, value.modelSetHash)
                    && Arrays.equals(nonce, value.nonce);
        }

        @Override public int hashCode() {
            return Objects.hash(Arrays.hashCode(keyId), nodeAddress, bootId, sequence,
                    issuedAtSeconds, expiresAtSeconds, decision, evidenceFlags,
                    policyVersion, Arrays.hashCode(modelSetHash), Arrays.hashCode(nonce));
        }
    }

    public static final class Assertion {
        public final Claims claims;
        public final byte[] signature;

        private Assertion(Claims claims, byte[] signature) {
            this.claims = claims;
            this.signature = signature.clone();
        }
    }

    public static byte[] encodeChallenge(Challenge value) {
        Objects.requireNonNull(value, "value");
        ByteBuffer output = buffer(CHALLENGE_SIZE);
        output.put((byte) VERSION).putShort((short) value.nodeAddress);
        putU32(output, value.bootId); putU32(output, value.sequence);
        putU32(output, value.issuedAtSeconds); putU32(output, value.expiresAtSeconds);
        output.put(value.nonce);
        return output.array();
    }

    public static Challenge decodeChallenge(byte[] encoded) throws ProtocolException {
        ByteBuffer input = exactBuffer(encoded, CHALLENGE_SIZE);
        requireVersion(input);
        try {
            return new Challenge(Short.toUnsignedInt(input.getShort()), getU32(input),
                    getU32(input), getU32(input), getU32(input), read(input, NONCE_SIZE));
        } catch (IllegalArgumentException e) {
            throw protocol(e.getMessage());
        }
    }

    public static byte[] encodeClaims(Claims value) {
        Objects.requireNonNull(value, "value");
        ByteBuffer output = buffer(CLAIMS_SIZE);
        output.put((byte) VERSION).put(value.keyId).putShort((short) value.nodeAddress);
        putU32(output, value.bootId); putU32(output, value.sequence);
        putU32(output, value.issuedAtSeconds); putU32(output, value.expiresAtSeconds);
        output.put((byte) value.decision).put((byte) value.evidenceFlags)
                .putShort((short) value.policyVersion).put(value.modelSetHash).put(value.nonce);
        return output.array();
    }

    public static Claims decodeClaims(byte[] encoded) throws ProtocolException {
        ByteBuffer input = exactBuffer(encoded, CLAIMS_SIZE);
        requireVersion(input);
        try {
            return new Claims(read(input, KEY_ID_SIZE), Short.toUnsignedInt(input.getShort()),
                    getU32(input), getU32(input), getU32(input), getU32(input),
                    Byte.toUnsignedInt(input.get()), Byte.toUnsignedInt(input.get()),
                    Short.toUnsignedInt(input.getShort()), read(input, MODEL_HASH_SIZE),
                    read(input, NONCE_SIZE));
        } catch (IllegalArgumentException e) {
            throw protocol(e.getMessage());
        }
    }

    public static byte[] encodeAssertion(Claims claims, byte[] signature) {
        requireBytes(signature, SIGNATURE_SIZE, "signature");
        requireNonzero(Arrays.copyOfRange(signature, 0, 32), "signature.r");
        requireNonzero(Arrays.copyOfRange(signature, 32, 64), "signature.s");
        ByteBuffer output = buffer(ASSERTION_SIZE);
        output.put(encodeClaims(claims)).put(signature);
        return output.array();
    }

    public static Assertion decodeAssertion(byte[] encoded) throws ProtocolException {
        ByteBuffer input = exactBuffer(encoded, ASSERTION_SIZE);
        byte[] claimsBytes = read(input, CLAIMS_SIZE);
        byte[] signature = read(input, SIGNATURE_SIZE);
        try {
            requireNonzero(Arrays.copyOfRange(signature, 0, 32), "signature.r");
            requireNonzero(Arrays.copyOfRange(signature, 32, 64), "signature.s");
        } catch (IllegalArgumentException e) {
            throw protocol(e.getMessage());
        }
        return new Assertion(decodeClaims(claimsBytes), signature);
    }

    public static String hex(byte[] input) {
        StringBuilder output = new StringBuilder(input.length * 2);
        for (byte value : input) output.append(String.format("%02x", value & 0xff));
        return output.toString();
    }

    private static ByteBuffer buffer(int size) {
        return ByteBuffer.allocate(size).order(ByteOrder.BIG_ENDIAN);
    }

    private static ByteBuffer exactBuffer(byte[] encoded, int size) throws ProtocolException {
        if (encoded == null || encoded.length != size) throw protocol("invalid length");
        return ByteBuffer.wrap(encoded).order(ByteOrder.BIG_ENDIAN);
    }

    private static void requireVersion(ByteBuffer input) throws ProtocolException {
        if (Byte.toUnsignedInt(input.get()) != VERSION) throw protocol("unknown version");
    }

    private static byte[] read(ByteBuffer input, int size) {
        byte[] value = new byte[size]; input.get(value); return value;
    }

    private static void putU32(ByteBuffer output, long value) {
        if (value <= 0 || value > 0xffffffffL) throw new IllegalArgumentException("invalid u32");
        output.putInt((int) value);
    }

    private static long getU32(ByteBuffer input) { return Integer.toUnsignedLong(input.getInt()); }

    private static void validateCommon(int nodeAddress, long bootId, long sequence,
            long issued, long expires, byte[] nonce) {
        if (nodeAddress <= 0 || nodeAddress > 0x7fff) {
            throw new IllegalArgumentException("invalid nodeAddress");
        }
        if (bootId <= 0 || bootId > 0xffffffffL || sequence <= 0 || sequence > 0xffffffffL
                || issued < 0 || issued > 0xffffffffL || expires < issued
                || expires > 0xffffffffL || expires - issued > MAX_LIFETIME_SECONDS) {
            throw new IllegalArgumentException("invalid challenge lifetime");
        }
        requireBytes(nonce, NONCE_SIZE, "nonce"); requireNonzero(nonce, "nonce");
    }

    private static void requireBytes(byte[] value, int size, String name) {
        if (value == null || value.length != size) throw new IllegalArgumentException(name);
    }

    private static void requireNonzero(byte[] value, String name) {
        int combined = 0; for (byte item : value) combined |= item;
        if (combined == 0) throw new IllegalArgumentException(name + " is zero");
    }

    private static ProtocolException protocol(String message) {
        return new ProtocolException(message == null ? "invalid payload" : message);
    }
}
