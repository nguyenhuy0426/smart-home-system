package com.example.smart_home_mobile_app.auth;

import android.app.Activity;
import android.content.Context;

import com.example.smart_home_mobile_app.R;
import com.google.android.gms.tasks.Task;
import com.google.firebase.auth.AuthCredential;
import com.google.firebase.auth.FirebaseAuth;
import com.google.firebase.auth.FirebaseAuthException;
import com.google.firebase.auth.FirebaseAuthUserCollisionException;
import com.google.firebase.auth.FirebaseUser;
import com.google.firebase.auth.FacebookAuthProvider;
import com.google.firebase.auth.GoogleAuthProvider;
import com.google.firebase.auth.OAuthProvider;

import java.util.Arrays;

public class FirebaseAuthAdapter implements AuthAdapter {
    /** Provider id Firebase expects for the generic OAuth GitHub flow. */
    private static final String GITHUB_PROVIDER_ID = "github.com";

    private final FirebaseAuth auth;
    private final Messages messages;

    public FirebaseAuthAdapter(FirebaseAuth auth, Messages messages) {
        this.auth = auth;
        this.messages = messages;
    }

    @Override
    public AuthUser currentUser() {
        FirebaseUser user = auth.getCurrentUser();
        return user == null ? null : toAuthUser(user);
    }

    @Override
    public void signIn(String email, String password, AuthCallback callback) {
        auth.signInWithEmailAndPassword(email, password)
                .addOnSuccessListener(result -> {
                    FirebaseUser user = result.getUser();
                    callback.onResult(user == null
                            ? new AuthResult.Failure(messages.errorNoUser)
                            : new AuthResult.Success(toAuthUser(user)));
                })
                .addOnFailureListener(e -> callback.onResult(new AuthResult.Failure(safeMessage(e))));
    }

    @Override
    public void register(String email, String password, AuthCallback callback) {
        auth.createUserWithEmailAndPassword(email, password)
                .addOnSuccessListener(result -> {
                    FirebaseUser user = result.getUser();
                    callback.onResult(user == null
                            ? new AuthResult.Failure(messages.errorNoRegisteredUser)
                            : new AuthResult.Success(toAuthUser(user)));
                })
                .addOnFailureListener(e -> callback.onResult(new AuthResult.Failure(safeMessage(e))));
    }

    public void signInWithGoogleIdToken(String idToken, AuthCallback callback) {
        signInWithCredential(GoogleAuthProvider.getCredential(idToken, null), callback);
    }

    public void signInWithFacebookAccessToken(String accessToken, AuthCallback callback) {
        signInWithCredential(FacebookAuthProvider.getCredential(accessToken), callback);
    }

    /**
     * Signs in with GitHub through Firebase's generic OAuth provider, which hands the
     * user to a Custom Tab and comes back through the Activity.
     *
     * <p>Because that trip leaves the app, the process can be killed and recreated
     * before the result lands. {@link FirebaseAuth#getPendingAuthResult()} is the task
     * that survives that: when it is non-null a flow is already in flight, so this
     * listens to it instead of opening a second browser tab.
     */
    public void signInWithGitHub(Activity activity, AuthCallback callback) {
        Task<com.google.firebase.auth.AuthResult> pending = auth.getPendingAuthResult();
        if (pending != null) {
            reportWhenComplete(pending, callback);
            return;
        }
        // This app deliberately uses a named FirebaseApp. Bind the builder to the
        // same FirebaseAuth instance; the one-argument overload looks up the
        // default FirebaseApp and crashes before the Custom Tab can open.
        OAuthProvider provider = OAuthProvider.newBuilder(GITHUB_PROVIDER_ID, auth)
                .setScopes(Arrays.asList("read:user", "user:email"))
                .build();
        reportWhenComplete(auth.startActivityForSignInWithProvider(activity, provider), callback);
    }

    /**
     * Adds GitHub to the currently authenticated Firebase user without changing its UID.
     * This is the required Firebase recovery path when GitHub reports an email that is
     * already owned by an account signed in through Google or email/password.
     */
    public void linkGitHub(Activity activity, AuthCallback callback) {
        FirebaseUser user = auth.getCurrentUser();
        if (user == null) {
            callback.onResult(new AuthResult.Failure(messages.errorNoUser));
            return;
        }
        // Do not reuse getPendingAuthResult() here. Firebase exposes the same pending
        // task for a prior sign-in and for a link flow; replaying a failed sign-in
        // would report its old collision instead of linking the current FirebaseUser.
        OAuthProvider provider = OAuthProvider.newBuilder(GITHUB_PROVIDER_ID, auth)
                .setScopes(Arrays.asList("read:user", "user:email"))
                .build();
        reportWhenComplete(user.startActivityForLinkWithProvider(activity, provider), callback);
    }

    @Override
    public void signOut() {
        auth.signOut();
    }

    private void signInWithCredential(AuthCredential credential, AuthCallback callback) {
        reportWhenComplete(auth.signInWithCredential(credential), callback);
    }

    /** Translates a Firebase sign-in task into the app's {@link AuthResult} contract. */
    private void reportWhenComplete(Task<com.google.firebase.auth.AuthResult> task,
                                    AuthCallback callback) {
        task.addOnSuccessListener(result -> {
                    FirebaseUser user = result.getUser();
                    callback.onResult(user == null
                            ? new AuthResult.Failure(messages.errorNoUser)
                            : new AuthResult.Success(toAuthUser(user)));
                })
                .addOnFailureListener(e -> callback.onResult(new AuthResult.Failure(safeMessage(e))));
    }

    private AuthUser toAuthUser(FirebaseUser user) {
        return new AuthUser(user.getUid(), user.getEmail());
    }

    private String safeMessage(Throwable error) {
        // A federated provider (GitHub especially) can hand back an email that already
        // belongs to an email/password account. Firebase refuses to sign in and raises
        // this; without the explicit case it degrades into the opaque generic message.
        if (error instanceof FirebaseAuthUserCollisionException) {
            return messages.errorAccountExistsWithOtherCredential;
        }
        if (error instanceof FirebaseAuthException) {
            String code = ((FirebaseAuthException) error).getErrorCode();
            if ("ERROR_OPERATION_NOT_ALLOWED".equals(code)) {
                return messages.errorOperationNotAllowed;
            }
            if ("ERROR_EMAIL_ALREADY_IN_USE".equals(code)) {
                return messages.errorEmailAlreadyInUse;
            }
            if ("ERROR_WEAK_PASSWORD".equals(code)) {
                return messages.errorWeakPassword;
            }
            if ("ERROR_INVALID_EMAIL".equals(code)) {
                return messages.errorInvalidEmail;
            }
            if ("ERROR_NETWORK_REQUEST_FAILED".equals(code)) {
                return messages.errorNetwork;
            }
        }
        String message = error.getMessage();
        return message == null || message.trim().isEmpty() ? messages.errorGeneric : message;
    }

    /**
     * All user-facing strings emitted by this adapter, resolved from resources.
     * Kept as a plain holder so the JVM tests can build auth results without an
     * Android Context (they use {@link #defaults()}).
     */
    public static final class Messages {
        public final String errorNoUser;
        public final String errorNoRegisteredUser;
        public final String errorOperationNotAllowed;
        public final String errorEmailAlreadyInUse;
        public final String errorWeakPassword;
        public final String errorInvalidEmail;
        public final String errorNetwork;
        public final String errorAccountExistsWithOtherCredential;
        public final String errorGeneric;

        private Messages(String errorNoUser, String errorNoRegisteredUser,
                         String errorOperationNotAllowed, String errorEmailAlreadyInUse,
                         String errorWeakPassword, String errorInvalidEmail,
                         String errorNetwork, String errorAccountExistsWithOtherCredential,
                         String errorGeneric) {
            this.errorNoUser = errorNoUser;
            this.errorNoRegisteredUser = errorNoRegisteredUser;
            this.errorOperationNotAllowed = errorOperationNotAllowed;
            this.errorEmailAlreadyInUse = errorEmailAlreadyInUse;
            this.errorWeakPassword = errorWeakPassword;
            this.errorInvalidEmail = errorInvalidEmail;
            this.errorNetwork = errorNetwork;
            this.errorAccountExistsWithOtherCredential = errorAccountExistsWithOtherCredential;
            this.errorGeneric = errorGeneric;
        }

        /** Strings resolved from the app resources (use this in production paths). */
        public static Messages from(Context context) {
            return new Messages(
                    context.getString(R.string.auth_error_no_user),
                    context.getString(R.string.auth_error_no_registered_user),
                    context.getString(R.string.auth_error_operation_not_allowed),
                    context.getString(R.string.auth_error_email_already_in_use),
                    context.getString(R.string.auth_error_weak_password),
                    context.getString(R.string.auth_error_invalid_email),
                    context.getString(R.string.auth_error_network),
                    context.getString(R.string.auth_error_account_exists_with_other_credential),
                    context.getString(R.string.auth_error_generic));
        }

        /** Vietnamese defaults used when no Context is available (JVM tests). */
        static Messages defaults() {
            return new Messages(
                    "Firebase không trả về người dùng đã xác thực",
                    "Firebase không trả về người dùng đã đăng ký",
                    "Phương thức đăng nhập này chưa được bật trong Firebase Authentication.",
                    "Email này đã có tài khoản. Hãy quay lại và đăng nhập.",
                    "Mật khẩu chưa đáp ứng chính sách bảo mật của Firebase.",
                    "Địa chỉ email không hợp lệ.",
                    "Không kết nối được Firebase. Hãy kiểm tra mạng và thử lại.",
                    "Email của tài khoản này đã được dùng với một cách đăng nhập khác. "
                            + "Hãy đăng nhập bằng cách cũ, rồi liên kết thêm nhà cung cấp này.",
                    "Xác thực Firebase thất bại");
        }
    }
}
