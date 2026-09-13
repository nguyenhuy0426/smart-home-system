package com.android.smarthome.mesh;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertNotEquals;
import static org.junit.Assert.assertThrows;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

import java.lang.reflect.Field;
import java.lang.reflect.Modifier;
import java.net.ProtocolException;
import java.util.LinkedHashMap;
import java.util.Map;
import org.junit.Test;

/**
 * Guards the vendor opcode number space.
 *
 * Two pairs used to share a number: OP_ACCESS_STATUS with OP_RELAY_CTRL (0x04) and
 * OP_KEYPAD_CMD with OP_FACE_CHALLENGE_REQUEST (0x05). The firmware dispatches purely
 * on the opcode, so a face-challenge request arrived at the node as a keypad command
 * string. These tests exist so a future edit cannot quietly collapse them again.
 */
public final class MeshVendorOpcodeTest {

    /** Every OP_* constant on the codec, keyed by name. */
    private static Map<String, Integer> opcodes() throws Exception {
        Map<String, Integer> found = new LinkedHashMap<>();
        for (Field field : MeshVendorCodec.class.getDeclaredFields()) {
            if (!field.getName().startsWith("OP_")) continue;
            if (!Modifier.isStatic(field.getModifiers())) continue;
            if (field.getType() != int.class) continue;
            found.put(field.getName(), field.getInt(null));
        }
        return found;
    }

    @Test
    public void everyOpcodeConstantIsUnique() throws Exception {
        Map<String, Integer> all = opcodes();
        assertTrue("expected the codec to declare opcodes", all.size() >= 10);
        Map<Integer, String> seen = new LinkedHashMap<>();
        for (Map.Entry<String, Integer> entry : all.entrySet()) {
            String clash = seen.put(entry.getValue(), entry.getKey());
            if (clash != null) {
                fail(String.format("opcode 0x%02x is claimed by both %s and %s",
                        entry.getValue(), clash, entry.getKey()));
            }
        }
    }

    @Test
    public void collidingPairsStayApart() {
        assertNotEquals("OP_ACCESS_STATUS must not reuse OP_RELAY_CTRL's number",
                MeshVendorCodec.OP_RELAY_CTRL, MeshVendorCodec.OP_ACCESS_STATUS);
        assertNotEquals("OP_FACE_CHALLENGE_REQUEST must not reuse OP_KEYPAD_CMD's number",
                MeshVendorCodec.OP_KEYPAD_CMD, MeshVendorCodec.OP_FACE_CHALLENGE_REQUEST);
    }

    /** New opcodes live at 0x0B and above, per the provisioning spec's PHASE 3 note. */
    @Test
    public void reassignedOpcodesUseTheReservedHighRange() {
        assertTrue("OP_ACCESS_STATUS should have moved into the >= 0x0B range",
                MeshVendorCodec.OP_ACCESS_STATUS >= 0x0b);
        assertTrue("OP_FACE_CHALLENGE_REQUEST should have moved into the >= 0x0B range",
                MeshVendorCodec.OP_FACE_CHALLENGE_REQUEST >= 0x0b);
    }

    @Test
    public void challengeRequestDecodesOnlyUnderItsOwnOpcode() throws Exception {
        byte[] wire = MeshVendorCodec.encodeChallengeRequest(
                new MeshMessages.ChallengeRequest(0x01020304L, 0x05060708L));

        Object decoded = MeshVendorCodec.decode(
                MeshVendorCodec.OP_FACE_CHALLENGE_REQUEST, wire);
        assertTrue("face challenge must decode as a ChallengeRequest",
                decoded instanceof MeshMessages.ChallengeRequest);
        assertEquals(0x01020304L, ((MeshMessages.ChallengeRequest) decoded).bootId);

        // OP_KEYPAD_CMD is a gateway -> node command string with no inbound decoder.
        // Before the split it shared 0x05 and swallowed this payload.
        assertThrows("OP_KEYPAD_CMD must not decode a face challenge",
                ProtocolException.class,
                () -> MeshVendorCodec.decode(MeshVendorCodec.OP_KEYPAD_CMD, wire));
    }

    @Test
    public void accessStatusDecodesOnlyUnderItsOwnOpcode() throws Exception {
        byte[] eventId = new byte[16];
        for (int i = 0; i < eventId.length; i++) eventId[i] = (byte) (i + 1);
        byte[] wire = MeshVendorCodec.encodeAccessStatus(
                new MeshMessages.AccessStatus(eventId, 3, 2, 1));

        Object decoded = MeshVendorCodec.decode(MeshVendorCodec.OP_ACCESS_STATUS, wire);
        assertTrue("access status must decode as an AccessStatus",
                decoded instanceof MeshMessages.AccessStatus);

        // OP_RELAY_CTRL is gateway -> node only. It must never decode node telemetry.
        assertThrows("OP_RELAY_CTRL must not decode an access status",
                ProtocolException.class,
                () -> MeshVendorCodec.decode(MeshVendorCodec.OP_RELAY_CTRL, wire));
    }
}
