package com.example.smart_home_mobile_app.notifications;

import android.content.Context;
import android.util.Base64;

import com.example.smart_home_mobile_app.firebase.FirebaseBootstrap;
import com.example.smart_home_mobile_app.firebase.FirebaseServices;
import com.google.firebase.auth.FirebaseUser;
import com.google.firebase.messaging.FirebaseMessaging;

import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.LinkedHashMap;
import java.util.Map;

/** Registers FCM tokens per authenticated user; no home id is trusted from the device. */
public final class PushTokenRegistrar {
    private PushTokenRegistrar() { }

    public static void registerCurrentUser(Context context) {
        FirebaseMessaging.getInstance().getToken().addOnCompleteListener(task -> {
            if (task.isSuccessful() && task.getResult() != null) {
                persist(context.getApplicationContext(), task.getResult());
            }
        });
    }

    public static void persist(Context context, String token) {
        if (token == null || token.trim().isEmpty()) return;
        try {
            FirebaseServices services = FirebaseBootstrap.initialize(context);
            FirebaseUser user = services.auth.getCurrentUser();
            if (user == null) return;
            Map<String, Object> value = new LinkedHashMap<>();
            value.put("token", token);
            value.put("platform", "android");
            value.put("updatedAtEpochMs", System.currentTimeMillis());
            services.database.getReference("pushTokens")
                    .child(user.getUid())
                    .child(tokenId(token))
                    .setValue(value);
        } catch (Throwable ignored) {
            // Token registration retries naturally on next authentication/token refresh.
        }
    }

    private static String tokenId(String token) throws Exception {
        byte[] digest = MessageDigest.getInstance("SHA-256")
                .digest(token.getBytes(StandardCharsets.UTF_8));
        return Base64.encodeToString(digest, Base64.URL_SAFE | Base64.NO_PADDING | Base64.NO_WRAP);
    }
}
