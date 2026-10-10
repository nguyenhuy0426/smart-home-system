package com.example.smart_home_mobile_app.security;

import android.util.Base64;

import java.nio.charset.StandardCharsets;
import java.security.KeyFactory;
import java.security.PublicKey;
import java.security.spec.MGF1ParameterSpec;
import java.security.spec.X509EncodedKeySpec;
import java.util.Arrays;

import javax.crypto.Cipher;
import javax.crypto.spec.OAEPParameterSpec;
import javax.crypto.spec.PSource;

/** Encrypts a short-lived Wi-Fi password to the gateway's Android Keystore public key. */
public final class ProvisioningCrypto {
    public static final String ALGORITHM = "RSA-OAEP-256";
    private static final int MAX_CIPHERTEXT_BYTES = 1024;

    private ProvisioningCrypto() { }

    public static String encryptPassword(String publicKeyBase64, String homeId, String requestId,
                                         char[] password) throws Exception {
        if (publicKeyBase64 == null || publicKeyBase64.trim().isEmpty()) {
            throw new IllegalArgumentException("Gateway public key is unavailable");
        }
        if (password == null || password.length == 0) {
            throw new IllegalArgumentException("Wi-Fi password is required");
        }
        byte[] encodedKey = Base64.decode(publicKeyBase64, Base64.NO_WRAP);
        byte[] plain = null;
        try {
            PublicKey key = KeyFactory.getInstance("RSA")
                    .generatePublic(new X509EncodedKeySpec(encodedKey));
            plain = new String(password).getBytes(StandardCharsets.UTF_8);
            Cipher cipher = Cipher.getInstance("RSA/ECB/OAEPWithSHA-256AndMGF1Padding");
            cipher.init(Cipher.ENCRYPT_MODE, key, oaepSpec(homeId, requestId));
            byte[] encrypted = cipher.doFinal(plain);
            if (encrypted.length > MAX_CIPHERTEXT_BYTES) {
                throw new IllegalArgumentException("Unexpected encrypted credential size");
            }
            return Base64.encodeToString(encrypted, Base64.NO_WRAP);
        } finally {
            Arrays.fill(encodedKey, (byte) 0);
            if (plain != null) Arrays.fill(plain, (byte) 0);
        }
    }

    private static OAEPParameterSpec oaepSpec(String homeId, String requestId) {
        String label = "sh-provision-v1|" + homeId + "|" + requestId;
        return new OAEPParameterSpec("SHA-256", "MGF1", MGF1ParameterSpec.SHA256,
                new PSource.PSpecified(label.getBytes(StandardCharsets.UTF_8)));
    }
}
