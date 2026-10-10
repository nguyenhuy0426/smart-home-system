package com.example.smart_home_mobile_app.repository;

import android.content.Context;

import androidx.annotation.NonNull;

import com.example.smart_home_mobile_app.R;
import com.example.smart_home_mobile_app.security.ProvisioningCrypto;
import com.google.firebase.database.DataSnapshot;
import com.google.firebase.database.DatabaseError;
import com.google.firebase.database.DatabaseReference;
import com.google.firebase.database.FirebaseDatabase;
import com.google.firebase.database.ValueEventListener;

import java.util.LinkedHashMap;
import java.util.Arrays;
import java.util.Map;
import java.util.UUID;

/**
 * Writes Wi-Fi provisioning requests for the gateway to pick up.
 *
 * <p>Contract (verified against {@code SmartHomeGatewayService.pollProvisionRequests()}):
 * the phone writes {@code homes/{homeId}/provisionRequests/{requestId}} with
 * {@code status="pending"} plus {@code qrPayload}/{@code ssid}/{@code password}/
 * {@code roomId}/{@code requestedBy}. The gateway polls every 3 s, claims pending
 * requests by rewriting them to {@code status="processing"} (redacting the password),
 * and finally replaces the document with {@code status="success"|"failed"} plus a
 * human-readable {@code message}.</p>
 *
 * <p>The password is stored only for the short claim window and the gateway redacts it
 * immediately on claim; this mirrors the gateway's own designed flow.</p>
 */
public class QrProvisioningRepository {

    /** Lifecycle of a provisioning request as observed from Firebase. */
    public enum ProvisionStatus { WAITING, PROCESSING, SUCCESS, FAILED }

    /** Called once per submit attempt with the request id, or a non-null errorMessage. */
    public interface SubmitCallback {
        void onSubmit(String requestId, String errorMessage);
    }

    /** Called on every observed status change until SUCCESS/FAILED or {@link #cancel()}. */
    public interface StatusListener {
        void onStatusUpdate(ProvisionStatus status, String message);
    }

    private final FirebaseDatabase database;
    private final Messages messages;
    private DatabaseReference activeRequestRef;
    private ValueEventListener activeListener;

    public QrProvisioningRepository(FirebaseDatabase database, Messages messages) {
        this.database = database;
        this.messages = messages;
    }

    public void submit(String homeId, String requestedBy, String qrText,
                       String ssid, String password, String roomId,
                       SubmitCallback submitCallback, StatusListener statusListener) {
        cancel();
        if (database == null || submitCallback == null || statusListener == null) {
            if (submitCallback != null) {
                submitCallback.onSubmit(null, messages.rtdbNotReady);
            }
            return;
        }
        // UUID (not push()) so the segment passes the app's own RTDB path validation.
        String requestId = UUID.randomUUID().toString();
        DatabaseReference ref = database.getReference("homes")
                .child(homeId)
                .child("provisionRequests")
                .child(requestId);
        database.getReference("homes").child(homeId).child("provisioning").child("publicKey")
                .get().addOnCompleteListener(keyTask -> {
                    if (!keyTask.isSuccessful()) {
                        submitCallback.onSubmit(null, message(keyTask.getException()));
                        return;
                    }
                    String publicKey = stringValue(keyTask.getResult().child("publicKeyBase64"));
                    String keyId = stringValue(keyTask.getResult().child("keyId"));
                    if (publicKey.isEmpty() || keyId.isEmpty()
                            || longValue(keyTask.getResult().child("version")) != 1L) {
                        submitCallback.onSubmit(null, messages.gatewayKeyUnavailable);
                        return;
                    }
                    char[] passwordChars = (password == null ? "" : password).toCharArray();
                    final String encryptedPassword;
                    try {
                        encryptedPassword = ProvisioningCrypto.encryptPassword(
                                publicKey, homeId, requestId, passwordChars);
                    } catch (Exception error) {
                        submitCallback.onSubmit(null, messages.gatewayKeyUnavailable);
                        return;
                    } finally {
                        Arrays.fill(passwordChars, '\0');
                    }
                    long now = System.currentTimeMillis();
                    Map<String, Object> request = new LinkedHashMap<>();
                    request.put("status", "pending");
                    request.put("qrPayload", qrText == null ? "" : qrText);
                    request.put("ssid", ssid == null ? "" : ssid);
                    request.put("passwordCiphertext", encryptedPassword);
                    Map<String, Object> encryption = new LinkedHashMap<>();
                    encryption.put("version", 1);
                    encryption.put("algorithm", ProvisioningCrypto.ALGORITHM);
                    encryption.put("keyId", keyId);
                    request.put("encryption", encryption);
                    request.put("roomId", roomId == null ? "" : roomId);
                    request.put("requestedBy", requestedBy == null ? "" : requestedBy);
                    request.put("createdAtEpochMs", now);
                    request.put("expiresAtEpochMs", now + 120_000L);
                    ref.setValue(request).addOnCompleteListener(task -> {
                        if (!task.isSuccessful()) {
                            submitCallback.onSubmit(null, message(task.getException()));
                            return;
                        }
                        submitCallback.onSubmit(requestId, null);
                        listenForResult(ref, statusListener);
                    });
                });
    }

    private void listenForResult(DatabaseReference ref, StatusListener statusListener) {
        ValueEventListener valueListener = new ValueEventListener() {
            @Override
            public void onDataChange(@NonNull DataSnapshot snapshot) {
                if (statusListener == null) return;
                String status = stringValue(snapshot.child("status"));
                String message = stringValue(snapshot.child("message"));
                switch (status) {
                    case "pending":
                        statusListener.onStatusUpdate(ProvisionStatus.WAITING, message);
                        break;
                    case "processing":
                        statusListener.onStatusUpdate(ProvisionStatus.PROCESSING, message);
                        break;
                    case "success":
                        cancel();
                        statusListener.onStatusUpdate(ProvisionStatus.SUCCESS, message);
                        break;
                    case "failed":
                        cancel();
                        statusListener.onStatusUpdate(ProvisionStatus.FAILED, message);
                        break;
                    default:
                        break;
                }
            }

            @Override
            public void onCancelled(@NonNull DatabaseError error) {
                cancel();
                if (statusListener != null) {
                    statusListener.onStatusUpdate(ProvisionStatus.FAILED, message(error));
                }
            }
        };
        activeRequestRef = ref;
        activeListener = valueListener;
        ref.addValueEventListener(valueListener);
    }

    /** Stops observing the active request (idempotent, safe from any state). */
    public void cancel() {
        if (activeRequestRef != null && activeListener != null) {
            activeRequestRef.removeEventListener(activeListener);
        }
        activeRequestRef = null;
        activeListener = null;
    }

    private String stringValue(DataSnapshot snapshot) {
        Object value = snapshot.getValue();
        return value instanceof String ? (String) value : "";
    }

    private long longValue(DataSnapshot snapshot) {
        Object value = snapshot.getValue();
        return value instanceof Number ? ((Number) value).longValue() : 0L;
    }

    private String message(Exception error) {
        String text = error == null ? null : error.getMessage();
        return text == null || text.trim().isEmpty()
                ? messages.dbWriteFailed
                : text;
    }

    private String message(DatabaseError error) {
        String text = error == null ? null : error.getMessage();
        return text == null || text.trim().isEmpty()
                ? messages.dbWriteFailed
                : text;
    }

    /**
     * All user-facing strings emitted by this repository, resolved from
     * resources. Kept as a plain holder so the JVM tests can exercise the
     * repository without an Android Context (they use {@link #defaults()}).
     */
    public static final class Messages {
        public final String rtdbNotReady;
        public final String dbWriteFailed;
        public final String gatewayKeyUnavailable;

        private Messages(String rtdbNotReady, String dbWriteFailed, String gatewayKeyUnavailable) {
            this.rtdbNotReady = rtdbNotReady;
            this.dbWriteFailed = dbWriteFailed;
            this.gatewayKeyUnavailable = gatewayKeyUnavailable;
        }

        /** Strings resolved from the app resources (use this in production paths). */
        public static Messages from(Context context) {
            return new Messages(
                    context.getString(R.string.repo_rtdb_not_ready),
                    context.getString(R.string.repo_db_write_failed),
                    context.getString(R.string.qr_error_gateway_key_unavailable));
        }

        /** Vietnamese defaults used when no Context is available (JVM tests). */
        static Messages defaults() {
            return new Messages(
                    "Realtime Database chưa sẵn sàng",
                    "Không thể ghi Realtime Database",
                    "Gateway chưa sẵn sàng để nhận yêu cầu cấp Wi-Fi");
        }
    }
}
