// tests/com/android/smarthome/face/FaceModelManifestTest.java
package com.android.smarthome.face;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertThrows;

import org.junit.Test;

public class FaceModelManifestTest {

    private static final String VALID_JSON = "{"
        + "\"schema_version\":2,"
        + "\"face_unlock_enabled\":false,"
        + "\"model_set_hash_sha256\":\"4295c60a994031d029532ac7d373299bb0221b15b9f5bdb3c8f0e6121bd0c695\","
        + "\"recognition\":{\"cosine_threshold\":0.40,\"second_best_margin\":0.05,\"threshold_calibrated\":false},"
        + "\"pad\":{\"pad_real_threshold\":0.85},"
        + "\"consensus\":{\"identity_enter_threshold\":0.40,\"identity_keep_threshold\":0.35},"
        + "\"schedule\":{\"pad_samples_min\":3,\"pad_samples_max\":5,\"pad_window_ms_min\":600,\"pad_window_ms_max\":1200}"
        + "}";

    @Test
    public void parsesAllFields() {
        FaceModelManifest manifest = FaceModelManifest.parse(VALID_JSON);
        assertFalse(manifest.faceUnlockEnabled());
        assertEquals(0.40, manifest.cosineThreshold(), 1e-9);
        assertEquals(0.05, manifest.secondBestMargin(), 1e-9);
        assertEquals(0.85, manifest.padRealThreshold(), 1e-9);
        assertEquals(0.40, manifest.identityEnterThreshold(), 1e-9);
        assertEquals(0.35, manifest.identityKeepThreshold(), 1e-9);
        assertEquals(3, manifest.padSamplesMin());
        assertEquals(5, manifest.padSamplesMax());
        assertEquals(600L, manifest.padWindowMsMin());
        assertEquals(1200L, manifest.padWindowMsMax());
    }

    @Test
    public void decodesModelSetHashToThirtyTwoBytes() {
        FaceModelManifest manifest = FaceModelManifest.parse(VALID_JSON);
        byte[] hash = manifest.modelSetHash();
        assertEquals(32, hash.length);
        assertEquals((byte) 0x42, hash[0]);
    }

    @Test
    public void modelSetHashAccessorReturnsClone() {
        FaceModelManifest manifest = FaceModelManifest.parse(VALID_JSON);
        byte[] first = manifest.modelSetHash();
        first[0] = 0;
        assertArrayEquals(manifest.modelSetHash(), manifest.modelSetHash());
        assertEquals((byte) 0x42, manifest.modelSetHash()[0]);
    }

    @Test
    public void rejectsMalformedJson() {
        assertThrows(IllegalArgumentException.class, () -> FaceModelManifest.parse("{not json"));
    }

    @Test
    public void rejectsMissingRequiredField() {
        assertThrows(IllegalArgumentException.class, () -> FaceModelManifest.parse("{\"schema_version\":2}"));
    }
}
