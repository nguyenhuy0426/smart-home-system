// src/com/android/smarthome/face/FaceModelManifest.java
package com.android.smarthome.face;

import org.json.JSONException;
import org.json.JSONObject;

public final class FaceModelManifest {

    private final boolean faceUnlockEnabled;
    private final byte[] modelSetHash;
    private final double cosineThreshold;
    private final double secondBestMargin;
    private final double padRealThreshold;
    private final double identityEnterThreshold;
    private final double identityKeepThreshold;
    private final int padSamplesMin;
    private final int padSamplesMax;
    private final long padWindowMsMin;
    private final long padWindowMsMax;

    private FaceModelManifest(
        boolean faceUnlockEnabled,
        byte[] modelSetHash,
        double cosineThreshold,
        double secondBestMargin,
        double padRealThreshold,
        double identityEnterThreshold,
        double identityKeepThreshold,
        int padSamplesMin,
        int padSamplesMax,
        long padWindowMsMin,
        long padWindowMsMax
    ) {
        this.faceUnlockEnabled = faceUnlockEnabled;
        this.modelSetHash = modelSetHash;
        this.cosineThreshold = cosineThreshold;
        this.secondBestMargin = secondBestMargin;
        this.padRealThreshold = padRealThreshold;
        this.identityEnterThreshold = identityEnterThreshold;
        this.identityKeepThreshold = identityKeepThreshold;
        this.padSamplesMin = padSamplesMin;
        this.padSamplesMax = padSamplesMax;
        this.padWindowMsMin = padWindowMsMin;
        this.padWindowMsMax = padWindowMsMax;
    }

    public static FaceModelManifest parse(String json) {
        try {
            JSONObject root = new JSONObject(json);
            JSONObject recognition = root.getJSONObject("recognition");
            JSONObject pad = root.getJSONObject("pad");
            JSONObject consensus = root.getJSONObject("consensus");
            JSONObject schedule = root.getJSONObject("schedule");
            String hex = root.getString("model_set_hash_sha256");
            if (hex.length() != 64) throw new IllegalArgumentException("model_set_hash_sha256");
            byte[] hash = new byte[32];
            for (int i = 0; i < 32; i++) {
                hash[i] = (byte) Integer.parseInt(hex.substring(i * 2, i * 2 + 2), 16);
            }
            return new FaceModelManifest(
                root.getBoolean("face_unlock_enabled"),
                hash,
                recognition.getDouble("cosine_threshold"),
                recognition.getDouble("second_best_margin"),
                pad.getDouble("pad_real_threshold"),
                consensus.getDouble("identity_enter_threshold"),
                consensus.getDouble("identity_keep_threshold"),
                schedule.getInt("pad_samples_min"),
                schedule.getInt("pad_samples_max"),
                schedule.getLong("pad_window_ms_min"),
                schedule.getLong("pad_window_ms_max")
            );
        } catch (JSONException | NumberFormatException e) {
            throw new IllegalArgumentException("Invalid MODEL_MANIFEST.json", e);
        }
    }

    public boolean faceUnlockEnabled() { return faceUnlockEnabled; }
    public byte[] modelSetHash() { return modelSetHash.clone(); }
    public double cosineThreshold() { return cosineThreshold; }
    public double secondBestMargin() { return secondBestMargin; }
    public double padRealThreshold() { return padRealThreshold; }
    public double identityEnterThreshold() { return identityEnterThreshold; }
    public double identityKeepThreshold() { return identityKeepThreshold; }
    public int padSamplesMin() { return padSamplesMin; }
    public int padSamplesMax() { return padSamplesMax; }
    public long padWindowMsMin() { return padWindowMsMin; }
    public long padWindowMsMax() { return padWindowMsMax; }
}
