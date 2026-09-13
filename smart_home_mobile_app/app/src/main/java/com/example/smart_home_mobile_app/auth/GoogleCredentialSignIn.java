package com.example.smart_home_mobile_app.auth;

import android.app.Activity;

import androidx.credentials.Credential;
import androidx.credentials.CredentialManager;
import androidx.credentials.CredentialManagerCallback;
import androidx.credentials.CustomCredential;
import androidx.credentials.GetCredentialRequest;
import androidx.credentials.GetCredentialResponse;
import androidx.credentials.exceptions.GetCredentialCancellationException;
import androidx.credentials.exceptions.GetCredentialException;
import androidx.credentials.exceptions.NoCredentialException;

import com.example.smart_home_mobile_app.R;
import com.google.android.libraries.identity.googleid.GetSignInWithGoogleOption;
import com.google.android.libraries.identity.googleid.GoogleIdTokenCredential;
import com.google.android.libraries.identity.googleid.GoogleIdTokenParsingException;

import java.util.function.Consumer;

/**
 * Obtains a Google ID token through the Credential Manager "Sign in with Google" flow.
 * The token is exchanged for a Firebase session by
 * {@link FirebaseAuthAdapter#signInWithGoogleIdToken}.
 */
public class GoogleCredentialSignIn {
    private final String serverClientId;

    public GoogleCredentialSignIn(String serverClientId) {
        this.serverClientId = serverClientId;
    }

    public void start(Activity activity, Consumer<String> onToken, Consumer<String> onError) {
        // Button-triggered flow: unlike GetGoogleIdOption (bottom sheet), this shows the
        // full Sign in with Google dialog, which can add an account when none exists.
        GetSignInWithGoogleOption option = new GetSignInWithGoogleOption.Builder(serverClientId).build();
        GetCredentialRequest request = new GetCredentialRequest.Builder()
                .addCredentialOption(option)
                .build();
        CredentialManager.create(activity).getCredentialAsync(
                activity,
                request,
                null,
                activity.getMainExecutor(),
                new CredentialManagerCallback<GetCredentialResponse, GetCredentialException>() {
                    @Override
                    public void onResult(GetCredentialResponse result) {
                        handleResponse(activity, result, onToken, onError);
                    }

                    @Override
                    public void onError(GetCredentialException e) {
                        if (e instanceof GetCredentialCancellationException) {
                            // Play Services also reports a server-side rejection of the caller
                            // (UNREGISTERED_ON_API_CONSOLE, surfaced by GMS as "Account reauth
                            // failed": the package name + signing SHA-1 has no matching Android
                            // OAuth client) as a plain cancellation, so a bare "cancelled" message
                            // hides a configuration fault the user cannot guess.
                            onError.accept(activity.getString(R.string.login_google_unregistered));
                        } else if (e instanceof NoCredentialException) {
                            onError.accept(activity.getString(R.string.login_google_no_account));
                        } else {
                            onError.accept(e.getMessage() != null
                                    ? e.getMessage()
                                    : activity.getString(R.string.login_google_failed));
                        }
                    }
                });
    }

    private void handleResponse(Activity activity, GetCredentialResponse response,
                                Consumer<String> onToken, Consumer<String> onError) {
        Credential credential = response.getCredential();
        if (!(credential instanceof CustomCredential)
                || !GoogleIdTokenCredential.TYPE_GOOGLE_ID_TOKEN_CREDENTIAL.equals(credential.getType())) {
            onError.accept(activity.getString(R.string.login_google_unsupported));
            return;
        }
        try {
            onToken.accept(GoogleIdTokenCredential.createFrom(((CustomCredential) credential).getData()).getIdToken());
        } catch (RuntimeException e) {
            onError.accept(activity.getString(R.string.login_google_bad_token));
        }
    }
}
