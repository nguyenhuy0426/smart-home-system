package com.android.smarthome.security;

import com.android.smarthome.mesh.MeshMessages;
import java.net.ProtocolException;
import java.util.Arrays;

/** Pure fail-closed challenge/assertion/result exchange; transport and signing stay external. */
public final class FaceAssertionExchange {
    public enum Result { IDLE, WAITING_CHALLENGE, WAITING_RESULT, GRANTED, DENIED }
    private static final long CHALLENGE_WAIT_SECONDS = 3;
    private int nodeAddress;
    private long deadline;
    private byte[] nonce;
    private Result result = Result.IDLE;

    public synchronized MeshMessages.ChallengeRequest begin(int destination, long appBootId,
            long appSequence, long nowSeconds) {
        if (destination <= 0 || destination > 0x7fff || nowSeconds < 0 || result == Result.WAITING_RESULT) {
            throw new IllegalStateException("exchange busy or invalid destination");
        }
        nodeAddress = destination;
        deadline = nowSeconds + CHALLENGE_WAIT_SECONDS;
        nonce = null;
        result = Result.WAITING_CHALLENGE;
        return new MeshMessages.ChallengeRequest(appBootId, appSequence);
    }

    public synchronized FaceAssertionCodec.Claims acceptChallenge(int source,
            FaceAssertionCodec.Challenge challenge, long nowSeconds, byte[] keyId,
            byte[] modelSetHash) throws ProtocolException {
        if (result != Result.WAITING_CHALLENGE || source != nodeAddress ||
                challenge.nodeAddress != nodeAddress || nowSeconds > deadline ||
                nowSeconds < challenge.issuedAtSeconds || nowSeconds > challenge.expiresAtSeconds) {
            deny("unsolicited, mismatched, or stale challenge");
        }
        nonce = challenge.nonce();
        result = Result.WAITING_RESULT;
        deadline = challenge.expiresAtSeconds;
        return new FaceAssertionCodec.Claims(keyId, challenge.nodeAddress,
                challenge.bootId, challenge.sequence, challenge.issuedAtSeconds,
                challenge.expiresAtSeconds, FaceAssertionCodec.DECISION_GRANT,
                FaceAssertionCodec.EVIDENCE_ALL, 1, modelSetHash, nonce);
    }

    public synchronized Result acceptResult(int source, MeshMessages.AssertionResult value,
            long nowSeconds) throws ProtocolException {
        if (result != Result.WAITING_RESULT || source != nodeAddress || nowSeconds > deadline ||
                nonce == null || !Arrays.equals(nonce, value.nonce())) {
            deny("unsolicited, mismatched, or stale assertion result");
        }
        result = value.accepted ? Result.GRANTED : Result.DENIED;
        nonce = null;
        return result;
    }

    public synchronized Result expire(long nowSeconds) {
        if ((result == Result.WAITING_CHALLENGE || result == Result.WAITING_RESULT) && nowSeconds > deadline) {
            result = Result.DENIED; nonce = null;
        }
        return result;
    }

    public synchronized Result result() { return result; }

    private void deny(String message) throws ProtocolException {
        result = Result.DENIED; nonce = null; throw new ProtocolException(message);
    }
}
