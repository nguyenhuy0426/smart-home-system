package com.android.smarthome.security;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertThrows;

import com.android.smarthome.mesh.MeshMessages;
import java.net.ProtocolException;
import java.util.Arrays;
import org.junit.Test;

public class FaceAssertionExchangeTest {
    private static byte[] bytes(int size, int value) { byte[] out=new byte[size]; Arrays.fill(out,(byte)value); return out; }

    @Test public void freshMatchingChallengeAndResultGrant() throws Exception {
        FaceAssertionExchange exchange=new FaceAssertionExchange();
        exchange.begin(0x120,1,2,100);
        FaceAssertionCodec.Challenge challenge=new FaceAssertionCodec.Challenge(0x120,3,4,101,108,bytes(16,5));
        FaceAssertionCodec.Claims claims=exchange.acceptChallenge(0x120,challenge,101,bytes(8,6),bytes(32,7));
        assertEquals(FaceAssertionCodec.EVIDENCE_ALL,claims.evidenceFlags);
        assertEquals(FaceAssertionExchange.Result.GRANTED,
                exchange.acceptResult(0x120,new MeshMessages.AssertionResult(bytes(16,5),true,0),102));
    }

    @Test public void wrongSourceAndNonceFailClosed() throws Exception {
        FaceAssertionExchange exchange=new FaceAssertionExchange(); exchange.begin(0x120,1,2,100);
        FaceAssertionCodec.Challenge challenge=new FaceAssertionCodec.Challenge(0x120,3,4,101,108,bytes(16,5));
        assertThrows(ProtocolException.class,()->exchange.acceptChallenge(0x121,challenge,101,bytes(8,6),bytes(32,7)));
        exchange.begin(0x120,1,3,102); exchange.acceptChallenge(0x120,challenge,102,bytes(8,6),bytes(32,7));
        assertThrows(ProtocolException.class,()->exchange.acceptResult(0x120,new MeshMessages.AssertionResult(bytes(16,9),true,0),103));
    }

    @Test public void expiredChallengeIsDenied() {
        FaceAssertionExchange exchange=new FaceAssertionExchange(); exchange.begin(0x120,1,2,100);
        FaceAssertionCodec.Challenge challenge=new FaceAssertionCodec.Challenge(0x120,3,4,101,108,bytes(16,5));
        assertThrows(ProtocolException.class,()->exchange.acceptChallenge(0x120,challenge,109,bytes(8,6),bytes(32,7)));
        assertEquals(FaceAssertionExchange.Result.DENIED,exchange.result());
    }
}
