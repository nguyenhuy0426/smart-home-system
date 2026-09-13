package com.android.smarthome.mesh;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.fail;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import org.junit.Test;

public final class MeshConfigSealerTest {

    /*
     * The shortest auth key the node's provisioning parser accepts
     * (provisioning_parser.c enforces >= 32; the password minimum is 8). The
     * tamper fixtures below predate sealConfig()'s field bounds and used
     * "K1"/"PASS" -- values the node could never actually have been provisioned
     * with. They exercise GCM, not the bounds, so they now use the shortest
     * inputs that are genuinely provisionable.
     */
    private static final String MIN_AUTH_KEY = "0123456789abcdef0123456789abcdef";

    /**
     * HKDF-SHA256(IKM = 00..0f, salt = f0..ff, info = "smarthome-wifi-seal-v1", L = 32).
     * Shared verbatim with the firmware test so the two implementations stay pinned
     * to the same derivation.
     */
    private static final String PROVISIONING_HKDF_KAT =
        "40b9a202687d3d0bb618dd63ca9ca24de06b75b878e59ddd4983f1160c734206";

    @Test
    public void testKeyDerivationDeterministic() {
        byte[] oob = new byte[16];
        Arrays.fill(oob, (byte) 0xAA);
        byte[] uuid = new byte[16];
        Arrays.fill(uuid, (byte) 0x55);

        byte[] key1 = MeshConfigSealer.INSTANCE.deriveKey(oob, uuid);
        byte[] key2 = MeshConfigSealer.INSTANCE.deriveKey(oob, uuid);

        assertNotNull(key1);
        assertEquals(32, key1.length);
        assertArrayEquals(key1, key2);
    }

    @Test
    public void testSealAndUnsealRoundtrip() {
        byte[] oob = "1234567890abcdef".getBytes(StandardCharsets.UTF_8);
        byte[] uuid = new byte[] {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15};

        byte[] key = MeshConfigSealer.INSTANCE.deriveKey(oob, uuid);

        char[] ssid = "MySecretHomeWiFi".toCharArray();
        char[] pass = "P@ssw0rd123!".toCharArray();
        String gw = "192.168.1.100";
        String node = "node_access_01";
        String room = "living_room";
        String auth = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

        byte[] sealed = MeshConfigSealer.INSTANCE.sealConfig(key, uuid, ssid, pass, gw, node, room, auth);
        assertNotNull(sealed);
        assertTrue(sealed.length > MeshConfigSealer.OVERHEAD);
        assertEquals(MeshConfigSealer.VERSION, sealed[0]);

        byte[] unsealed = MeshConfigSealer.INSTANCE.unseal(key, uuid, sealed);
        assertNotNull(unsealed);

        String pt = new String(unsealed, StandardCharsets.UTF_8);
        String expected = "MySecretHomeWiFi\u0000P@ssw0rd123!\u0000192.168.1.100\u0000node_access_01\u0000living_room\u00000123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\u0000";
        assertEquals(expected, pt);

    }

    @Test
    public void test1BitTamperingInCiphertextFails() {
        byte[] oob = "1234567890abcdef".getBytes(StandardCharsets.UTF_8);
        byte[] uuid = new byte[16];
        byte[] key = MeshConfigSealer.INSTANCE.deriveKey(oob, uuid);

        byte[] sealed = MeshConfigSealer.INSTANCE.sealConfig(
            key, uuid, "SSID".toCharArray(), "PASSW0RD".toCharArray(), "1.2.3.4", "N1", "R1", MIN_AUTH_KEY
        );

        // Tamper 1 bit in ciphertext (offset 15)
        byte[] tampered = sealed.clone();
        tampered[15] ^= 0x01;

        assertNull(MeshConfigSealer.INSTANCE.unseal(key, uuid, tampered));
    }

    @Test
    public void test1BitTamperingInTagFails() {
        byte[] oob = "1234567890abcdef".getBytes(StandardCharsets.UTF_8);
        byte[] uuid = new byte[16];
        byte[] key = MeshConfigSealer.INSTANCE.deriveKey(oob, uuid);

        byte[] sealed = MeshConfigSealer.INSTANCE.sealConfig(
            key, uuid, "SSID".toCharArray(), "PASSW0RD".toCharArray(), "1.2.3.4", "N1", "R1", MIN_AUTH_KEY
        );

        // Tamper 1 bit in tag (last byte)
        byte[] tampered = sealed.clone();
        tampered[tampered.length - 1] ^= 0x01;

        assertNull(MeshConfigSealer.INSTANCE.unseal(key, uuid, tampered));
    }

    @Test
    public void test1BitTamperingInNonceFails() {
        byte[] oob = "1234567890abcdef".getBytes(StandardCharsets.UTF_8);
        byte[] uuid = new byte[16];
        byte[] key = MeshConfigSealer.INSTANCE.deriveKey(oob, uuid);

        byte[] sealed = MeshConfigSealer.INSTANCE.sealConfig(
            key, uuid, "SSID".toCharArray(), "PASSW0RD".toCharArray(), "1.2.3.4", "N1", "R1", MIN_AUTH_KEY
        );

        // Tamper 1 bit in nonce (offset 2)
        byte[] tampered = sealed.clone();
        tampered[2] ^= 0x01;

        assertNull(MeshConfigSealer.INSTANCE.unseal(key, uuid, tampered));
    }

    @Test
    public void testWrongKeyFails() {
        byte[] oob1 = "1234567890abcdef".getBytes(StandardCharsets.UTF_8);
        byte[] oob2 = "fedcba0987654321".getBytes(StandardCharsets.UTF_8);
        byte[] uuid = new byte[16];
        byte[] key1 = MeshConfigSealer.INSTANCE.deriveKey(oob1, uuid);
        byte[] key2 = MeshConfigSealer.INSTANCE.deriveKey(oob2, uuid);

        byte[] sealed = MeshConfigSealer.INSTANCE.sealConfig(
            key1, uuid, "SSID".toCharArray(), "PASSW0RD".toCharArray(), "1.2.3.4", "N1", "R1", MIN_AUTH_KEY
        );

        assertNull(MeshConfigSealer.INSTANCE.unseal(key2, uuid, sealed));
    }

    /**
     * The AAD is the node UUID, so a payload sealed for one node must not open with
     * another node's UUID even if an attacker somehow holds the right key. This is the
     * property that binds a sealed configuration to exactly one physical device.
     */
    @Test
    public void testWrongUuidAsAadFails() {
        byte[] oob = "1234567890abcdef".getBytes(StandardCharsets.UTF_8);
        byte[] uuid = new byte[] {(byte) 0xdd, (byte) 0xdd, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6};
        byte[] otherUuid = uuid.clone();
        otherUuid[15] ^= 0x01;

        byte[] key = MeshConfigSealer.INSTANCE.deriveKey(oob, uuid);
        byte[] sealed = MeshConfigSealer.INSTANCE.sealConfig(
            key, uuid, "SSID".toCharArray(), "PASSW0RD".toCharArray(), "1.2.3.4", "N1", "R1", MIN_AUTH_KEY
        );

        assertNotNull(MeshConfigSealer.INSTANCE.unseal(key, uuid, sealed));
        assertNull(MeshConfigSealer.INSTANCE.unseal(key, otherUuid, sealed));
    }

    /**
     * Known-answer test pinning HKDF-SHA256 against the firmware.
     *
     * The same OOB/UUID pair and the same expected key appear in
     * the firmware test `test_provisioning.c` on both nodes. If either side ever changes its HKDF inputs --
     * salt, info string, or ordering -- exactly one of the two tests goes red instead of
     * the mismatch surfacing as a silent tag-verification failure on real hardware.
     */
    @Test
    public void testHkdfKnownAnswerMatchesFirmware() {
        byte[] oob = new byte[16];
        byte[] uuid = new byte[16];
        for (int i = 0; i < 16; i++) {
            oob[i] = (byte) i;
            uuid[i] = (byte) (0xf0 + i);
        }

        byte[] key = MeshConfigSealer.INSTANCE.deriveKey(oob, uuid);

        StringBuilder hex = new StringBuilder(key.length * 2);
        for (byte b : key) {
            hex.append(String.format("%02x", b));
        }
        assertEquals(PROVISIONING_HKDF_KAT, hex.toString());
    }

    /**
     * The field bounds the node will actually honour, pinned on this side.
     *
     * provisioning_parser.c refuses a field whose length is >= the app_config_t
     * slot (it must also store the NUL), and provisioning_parse_config() answers
     * with one bool -- the node cannot say which field was wrong. The gateway's
     * own identifier regex allows 128 characters while the node stores 63, so an
     * over-long room id used to produce a pairing attempt that just timed out.
     * These bounds move that failure to the point the plaintext is assembled,
     * where the field can still be named.
     */
    @Test
    public void testSealConfigRejectsFieldsTheNodeCannotStore() {
        byte[] oob = "1234567890abcdef".getBytes(StandardCharsets.UTF_8);
        byte[] uuid = new byte[] {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15};
        byte[] key = MeshConfigSealer.INSTANCE.deriveKey(oob, uuid);

        String gw = "192.168.1.100";
        String node = "node_access_01";
        String room = "living_room";
        String auth = "0123456789abcdef0123456789abcdef";
        char[] pass = "P@ssw0rd123!".toCharArray();

        // A full-length 32-octet SSID is legal per IEEE 802.11 and must be accepted.
        char[] maxSsid = repeat('S', MeshConfigSealer.MAX_SSID_LEN).toCharArray();
        assertNotNull(MeshConfigSealer.INSTANCE.sealConfig(
                key, uuid, maxSsid, pass.clone(), gw, node, room, auth));

        assertRejected(key, uuid, repeat('S', MeshConfigSealer.MAX_SSID_LEN + 1).toCharArray(),
                pass.clone(), gw, node, room, auth, "ssid");
        assertRejected(key, uuid, "wifi".toCharArray(), "short".toCharArray(),
                gw, node, room, auth, "password");
        assertRejected(key, uuid, "wifi".toCharArray(), pass.clone(),
                "1.2.3", node, room, auth, "gatewayIp");
        assertRejected(key, uuid, "wifi".toCharArray(), pass.clone(), gw,
                repeat('n', MeshConfigSealer.MAX_NODE_ID_LEN + 1), room, auth, "nodeId");
        assertRejected(key, uuid, "wifi".toCharArray(), pass.clone(), gw, node,
                repeat('r', MeshConfigSealer.MAX_ROOM_ID_LEN + 1), auth, "roomId");
        assertRejected(key, uuid, "wifi".toCharArray(), pass.clone(), gw, node, room,
                repeat('a', MeshConfigSealer.MAX_AUTH_KEY_LEN + 1), "authKey");
        assertRejected(key, uuid, "wifi".toCharArray(), pass.clone(), gw, node, room,
                repeat('a', MeshConfigSealer.MIN_AUTH_KEY_LEN - 1), "authKey");
    }

    private static String repeat(char c, int count) {
        StringBuilder builder = new StringBuilder();
        for (int i = 0; i < count; i++) { builder.append(c); }
        return builder.toString();
    }

    private static void assertRejected(byte[] key, byte[] uuid, char[] ssid, char[] pass,
            String gw, String node, String room, String auth, String expectedField) {
        try {
            MeshConfigSealer.INSTANCE.sealConfig(key, uuid, ssid, pass, gw, node, room, auth);
            fail("expected " + expectedField + " to be rejected");
        } catch (IllegalArgumentException expected) {
            assertTrue("message must name the offending field, was: " + expected.getMessage(),
                    expected.getMessage() != null && expected.getMessage().contains(expectedField));
        }
    }
}
