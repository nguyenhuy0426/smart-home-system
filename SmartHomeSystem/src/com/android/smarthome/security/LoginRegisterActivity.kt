package com.android.smarthome.security

import android.content.ActivityNotFoundException
import android.content.Intent
import android.content.pm.ApplicationInfo
import android.net.Uri
import android.os.Bundle
import android.util.Base64
import android.util.Log
import android.util.Patterns
import android.widget.Toast
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.credentials.CredentialManager
import androidx.credentials.CustomCredential
import androidx.credentials.GetCredentialRequest
import androidx.credentials.exceptions.GetCredentialCancellationException
import androidx.credentials.exceptions.GetCredentialException
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.lifecycleScope
import com.android.smarthome.gateway.ui.DashboardActivity
import com.android.smarthome.gateway.ui.AuthContent
import com.android.smarthome.gateway.ui.OnboardingScreen
import com.android.smarthome.gateway.ui.SmartHomeTheme
import com.google.android.libraries.identity.googleid.GetGoogleIdOption
import com.google.android.libraries.identity.googleid.GoogleIdTokenCredential
import com.google.android.libraries.identity.googleid.GoogleIdTokenCredential.Companion.TYPE_GOOGLE_ID_TOKEN_CREDENTIAL
import kotlinx.coroutines.launch
import org.json.JSONObject
import java.io.OutputStreamWriter
import java.net.HttpURLConnection
import java.net.URL
import java.nio.charset.StandardCharsets
import java.security.MessageDigest
import java.security.SecureRandom
import java.util.concurrent.Executors

class LoginRegisterActivity : ComponentActivity() {

    companion object {
        private const val TAG = "LoginRegisterActivity"
        private const val OAUTH_PENDING_PREFS = "smarthome_oauth_pending"
        private const val KEY_PENDING_PROVIDER = "provider"
        private const val KEY_PENDING_STATE = "state"
        private const val KEY_PENDING_VERIFIER = "verifier"
        private const val KEY_PENDING_STARTED_AT = "started_at"
        private const val OAUTH_FLOW_TTL_MS = 10 * 60 * 1_000L
    }

    private val executor = Executors.newSingleThreadExecutor()
    private var apiKey = ""
    private lateinit var oauthHandler: OAuthBackendHandler
    private lateinit var sessionStore: FirebaseSessionStore

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        // Read API key
        val secrets = OAuthBackendHandler.loadSecrets()
        apiKey = secrets?.optString("firebase_api_key", "") ?: ""
        sessionStore = FirebaseSessionStore(this)
        oauthHandler = OAuthBackendHandler(object : OAuthBackendHandler.TokenListener {
            override fun onTokenExchanged(session: FirebaseAuthSession) {
                runOnUiThread {
                    try {
                        sessionStore.save(session)
                        proceedToDashboard()
                    } catch (e: Exception) {
                        Log.e(TAG, "Could not protect the Firebase session", e)
                        Toast.makeText(
                            this@LoginRegisterActivity,
                            "Secure credential storage is unavailable",
                            Toast.LENGTH_LONG
                        ).show()
                    }
                }
            }

            override fun onTokenExchangeFailed(message: String) {
                runOnUiThread {
                    Toast.makeText(
                        this@LoginRegisterActivity,
                        "Sign-in failed. Check the provider configuration and try again.",
                        Toast.LENGTH_LONG
                    ).show()
                }
            }
        }).also { it.start() }

        // Check if already logged in
        if (sessionStore.load() != null) {
            proceedToDashboard()
            return
        }

        setContent {
            var onboardingComplete by remember {
                mutableStateOf(
                    getSharedPreferences("onboarding", MODE_PRIVATE)
                        .getBoolean("complete", false)
                )
            }
            var loading by remember { mutableStateOf(false) }
            if (!onboardingComplete) {
                OnboardingScreen {
                    getSharedPreferences("onboarding", MODE_PRIVATE).edit()
                        .putBoolean("complete", true).apply()
                    onboardingComplete = true
                }
            } else {
                SmartHomeTheme {
                    AuthContent(
                        onPasswordSubmit = { login, email, password ->
                            if (login) performLogin(email, password) { loading = it }
                            else performRegister(email, password) { loading = it }
                        },
                        onProvider = ::triggerOAuth,
                        onPreview = if (applicationInfo.flags and ApplicationInfo.FLAG_DEBUGGABLE != 0) {
                            { proceedToDashboard(preview = true) }
                        } else null,
                        loading = loading
                    )
                }
            }
        }
        handleOAuthCallback(intent)
    }

    @Composable
    fun AuthScreen() {
        var isLogin by remember { mutableStateOf(true) }
        var email by remember { mutableStateOf("") }
        var password by remember { mutableStateOf("") }
        var confirmPassword by remember { mutableStateOf("") }
        var isLoading by remember { mutableStateOf(false) }

        // Liquid Glass Theme: Warm Neutral Palette
        val backgroundBase = Color(0xFFFAF8F5) // Warm off-white
        val cardBackground = Color(0x99FFFFFF) // Translucent frosted white
        val textPrimary = Color(0xFF4A4540)    // Warm dark grey
        val textSecondary = Color(0xFF8A8078)  // Warm grey slate
        val accentTeal = Color(0xFF008080)     // Premium Teal
        val accentRose = Color(0xFFE98074)     // Soft Rose

        Box(
            modifier = Modifier
                .fillMaxSize()
                .background(backgroundBase),
            contentAlignment = Alignment.Center
        ) {
            Column(
                modifier = Modifier
                    .width(420.dp)
                    .clip(RoundedCornerShape(24.dp))
                    .background(cardBackground)
                    .border(1.dp, Color.White.copy(alpha = 0.5f), RoundedCornerShape(24.dp))
                    .padding(32.dp),
                horizontalAlignment = Alignment.CenterHorizontally
            ) {
                // App Logo Title
                Text(
                    text = "SMART HOME",
                    fontSize = 28.sp,
                    fontWeight = FontWeight.Bold,
                    color = accentTeal,
                    letterSpacing = 2.sp
                )
                Text(
                    text = "Gateway Portal",
                    fontSize = 14.sp,
                    color = textSecondary,
                    modifier = Modifier.padding(bottom = 24.dp)
                )

                OutlinedTextField(
                    value = email,
                    onValueChange = { email = it },
                    label = { Text("Email Address") },
                    modifier = Modifier.fillMaxWidth().padding(bottom = 12.dp),
                    colors = OutlinedTextFieldDefaults.colors(
                        focusedBorderColor = accentTeal,
                        focusedLabelColor = accentTeal
                    )
                )

                OutlinedTextField(
                    value = password,
                    onValueChange = { password = it },
                    label = { Text("Password") },
                    visualTransformation = PasswordVisualTransformation(),
                    modifier = Modifier.fillMaxWidth().padding(bottom = 12.dp),
                    colors = OutlinedTextFieldDefaults.colors(
                        focusedBorderColor = accentTeal,
                        focusedLabelColor = accentTeal
                    )
                )

                if (!isLogin) {
                    OutlinedTextField(
                        value = confirmPassword,
                        onValueChange = { confirmPassword = it },
                        label = { Text("Confirm Password") },
                        visualTransformation = PasswordVisualTransformation(),
                        modifier = Modifier.fillMaxWidth().padding(bottom = 16.dp),
                        colors = OutlinedTextFieldDefaults.colors(
                            focusedBorderColor = accentTeal,
                            focusedLabelColor = accentTeal
                        )
                    )
                }

                if (isLoading) {
                    CircularProgressIndicator(color = accentTeal, modifier = Modifier.padding(16.dp))
                } else {
                    Button(
                        onClick = {
                            if (isLogin) {
                                performLogin(email, password) { isLoading = it }
                            } else {
                                if (password == confirmPassword) {
                                    performRegister(email, password) { isLoading = it }
                                } else {
                                    Toast.makeText(
                                        this@LoginRegisterActivity,
                                        "Passwords do not match",
                                        Toast.LENGTH_SHORT
                                    ).show()
                                }
                            }
                        },
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(bottom = 12.dp)
                            .heightIn(min = 48.dp),
                        colors = ButtonDefaults.buttonColors(containerColor = accentTeal)
                    ) {
                        Text(if (isLogin) "Sign In" else "Create Account")
                    }

                    // OAuth Options
                    Text("Or sign in with", color = textSecondary, fontSize = 12.sp, modifier = Modifier.padding(vertical = 8.dp))
                    
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(8.dp)
                    ) {
                        Button(
                            onClick = { triggerOAuth("google") },
                            colors = ButtonDefaults.buttonColors(containerColor = Color.White),
                            modifier = Modifier.weight(1f).height(48.dp)
                                .border(1.dp, Color.LightGray, RoundedCornerShape(8.dp))
                        ) {
                            Text("Google", color = textPrimary)
                        }
                        Button(
                            onClick = { triggerOAuth("facebook") },
                            colors = ButtonDefaults.buttonColors(containerColor = Color.White),
                            modifier = Modifier.weight(1f).height(48.dp)
                                .border(1.dp, Color.LightGray, RoundedCornerShape(8.dp))
                        ) {
                            Text("Facebook", color = textPrimary)
                        }
                        Button(
                            onClick = { triggerOAuth("apple") },
                            colors = ButtonDefaults.buttonColors(containerColor = Color.White),
                            modifier = Modifier.weight(1f).height(48.dp)
                                .border(1.dp, Color.LightGray, RoundedCornerShape(8.dp))
                        ) {
                            Text("Apple", color = textPrimary)
                        }
                    }

                    Spacer(modifier = Modifier.height(16.dp))

                    TextButton(onClick = { isLogin = !isLogin }) {
                        Text(
                            text = if (isLogin) "Don't have an account? Sign Up" else "Already have an account? Sign In",
                            color = accentRose
                        )
                    }
                }
            }
        }
    }

    private fun performLogin(email: String, password: String, loadingSetter: (Boolean) -> Unit) {
        if (!validateCredentials(email, password)) return
        performPasswordRequest(
            endpoint = "accounts:signInWithPassword",
            email = email,
            password = password,
            operation = "Login",
            loadingSetter = loadingSetter
        )
    }

    private fun performRegister(email: String, password: String, loadingSetter: (Boolean) -> Unit) {
        if (!validateCredentials(email, password)) return
        performPasswordRequest(
            endpoint = "accounts:signUp",
            email = email,
            password = password,
            operation = "Registration",
            loadingSetter = loadingSetter
        )
    }

    private fun performPasswordRequest(
        endpoint: String,
        email: String,
        password: String,
        operation: String,
        loadingSetter: (Boolean) -> Unit
    ) {
        loadingSetter(true)
        executor.submit {
            var conn: HttpURLConnection? = null
            try {
                val url = URL("https://identitytoolkit.googleapis.com/v1/$endpoint?key=$apiKey")
                conn = url.openConnection() as HttpURLConnection
                conn.requestMethod = "POST"
                conn.doOutput = true
                conn.connectTimeout = 10_000
                conn.readTimeout = 10_000
                conn.setRequestProperty("Content-Type", "application/json; charset=UTF-8")
                conn.setRequestProperty("Accept", "application/json")

                val body = JSONObject().apply {
                    put("email", email.trim())
                    put("password", password)
                    put("returnSecureToken", true)
                }

                OutputStreamWriter(conn.outputStream, StandardCharsets.UTF_8).use {
                    it.write(body.toString())
                }

                val responseCode = conn.responseCode
                if (responseCode in 200..299) {
                    val response = conn.inputStream.bufferedReader().use { it.readText() }
                    val json = JSONObject(response)
                    val session = FirebaseAuthSession.fromResponse(json)
                    sessionStore.save(session)
                    runOnUiThread { proceedToDashboard() }
                } else {
                    val errorBody = conn.errorStream?.bufferedReader()?.use { it.readText() }.orEmpty()
                    val firebaseError = firebaseErrorCode(errorBody)
                    Log.w(TAG, "$operation failed with HTTP $responseCode: $firebaseError")
                    runOnUiThread {
                        Toast.makeText(
                            this,
                            firebaseErrorMessage(firebaseError),
                            Toast.LENGTH_LONG
                        ).show()
                        loadingSetter(false)
                    }
                }
            } catch (e: Exception) {
                Log.e(TAG, "$operation exception", e)
                runOnUiThread {
                    Toast.makeText(
                        this,
                        "Unable to contact Firebase. Check the network and try again.",
                        Toast.LENGTH_LONG
                    ).show()
                    loadingSetter(false)
                }
            } finally {
                conn?.disconnect()
            }
        }
    }

    private fun firebaseErrorCode(responseBody: String): String = try {
        JSONObject(responseBody).optJSONObject("error")?.optString("message").orEmpty()
            .substringBefore(" : ")
            .ifBlank { "UNKNOWN" }
    } catch (_: Exception) {
        "UNKNOWN"
    }

    private fun firebaseErrorMessage(code: String): String = when (code) {
        "INVALID_LOGIN_CREDENTIALS", "EMAIL_NOT_FOUND", "INVALID_PASSWORD" ->
            "Email or password is incorrect. If you do not have an account, register first."
        "EMAIL_EXISTS" -> "This email is already registered. Please sign in instead."
        "OPERATION_NOT_ALLOWED" ->
            "Email/password sign-in is disabled in Firebase Authentication."
        "USER_DISABLED" -> "This account has been disabled."
        "TOO_MANY_ATTEMPTS_TRY_LATER" ->
            "Too many attempts. Please wait a moment and try again."
        "WEAK_PASSWORD" -> "The password is too weak. Use at least 6 characters."
        "INVALID_EMAIL" -> "Enter a valid email address."
        "API_KEY_INVALID", "PROJECT_NOT_FOUND" ->
            "Firebase configuration is invalid. Check the project's API key."
        else -> "Authentication failed ($code). Please try again."
    }

    private fun triggerOAuth(provider: String) {
        if (provider == "google") {
            triggerGoogleSignIn()
            return
        }
        val config = OAuthBackendHandler.loadProviderConfig(provider)
        if (config == null) {
            Toast.makeText(this, "This sign-in provider is not configured", Toast.LENGTH_LONG).show()
            return
        }
        val state = randomBase64Url(32)
        val verifier = if (config.pkceEnabled) randomBase64Url(64) else ""
        getSharedPreferences(OAUTH_PENDING_PREFS, MODE_PRIVATE).edit()
            .putString(KEY_PENDING_PROVIDER, provider)
            .putString(KEY_PENDING_STATE, state)
            .putString(KEY_PENDING_VERIFIER, verifier)
            .putLong(KEY_PENDING_STARTED_AT, System.currentTimeMillis())
            .apply()

        val authorizationUri = Uri.parse(config.authorizationEndpoint).buildUpon()
            .appendQueryParameter("client_id", config.clientId)
            .appendQueryParameter("redirect_uri", config.redirectUri)
            .appendQueryParameter("response_type", "code")
            .appendQueryParameter("scope", config.scope)
            .appendQueryParameter("state", state)
            .apply {
                if (provider == "apple") appendQueryParameter("response_mode", "query")
                if (verifier.isNotEmpty()) {
                    val challenge = MessageDigest.getInstance("SHA-256")
                        .digest(verifier.toByteArray(Charsets.US_ASCII))
                    appendQueryParameter(
                        "code_challenge",
                        Base64.encodeToString(
                            challenge,
                            Base64.URL_SAFE or Base64.NO_WRAP or Base64.NO_PADDING
                        )
                    )
                    appendQueryParameter("code_challenge_method", "S256")
                }
            }
            .build()
        try {
            startActivity(Intent(Intent.ACTION_VIEW, authorizationUri).apply {
                addCategory(Intent.CATEGORY_BROWSABLE)
            })
        } catch (_: ActivityNotFoundException) {
            clearPendingOAuth()
            Toast.makeText(this, "No secure browser is available", Toast.LENGTH_LONG).show()
        }
    }

    private fun triggerGoogleSignIn() {
        val clientId = OAuthBackendHandler.loadSecrets()
            ?.optString("google_web_client_id")
            .orEmpty()
        if (clientId.isBlank()) {
            Toast.makeText(this, "Google sign-in is not configured", Toast.LENGTH_LONG).show()
            return
        }

        val googleIdOption = GetGoogleIdOption.Builder()
            .setServerClientId(clientId)
            .setFilterByAuthorizedAccounts(false)
            .setAutoSelectEnabled(false)
            .build()
        val request = GetCredentialRequest.Builder()
            .addCredentialOption(googleIdOption)
            .build()

        lifecycleScope.launch {
            try {
                val credential = CredentialManager.create(this@LoginRegisterActivity)
                    .getCredential(this@LoginRegisterActivity, request)
                    .credential
                if (credential !is CustomCredential ||
                    credential.type != TYPE_GOOGLE_ID_TOKEN_CREDENTIAL) {
                    throw IllegalStateException("Google returned an unsupported credential")
                }
                val googleCredential = GoogleIdTokenCredential.createFrom(credential.data)
                oauthHandler.exchangeGoogleIdToken(googleCredential.idToken)
            } catch (_: GetCredentialCancellationException) {
                Toast.makeText(
                    this@LoginRegisterActivity,
                    "Google sign-in was canceled",
                    Toast.LENGTH_SHORT
                ).show()
            } catch (e: GetCredentialException) {
                Log.e(TAG, "Google Credential Manager failed", e)
                val consoleMisconfigured = e.message?.contains(
                    "Developer console is not set up correctly",
                    ignoreCase = true
                ) == true
                Toast.makeText(
                    this@LoginRegisterActivity,
                    if (consoleMisconfigured) {
                        "Google OAuth client is missing or mismatched for " +
                            "com.android.smarthome and this APK's SHA-1."
                    } else {
                        "Google sign-in failed: ${e.message ?: "credential unavailable"}"
                    },
                    Toast.LENGTH_LONG
                ).show()
            } catch (e: Exception) {
                Log.e(TAG, "Google sign-in failed", e)
                Toast.makeText(
                    this@LoginRegisterActivity,
                    "Google sign-in failed: ${e.message ?: "unknown error"}",
                    Toast.LENGTH_LONG
                ).show()
            }
        }
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        handleOAuthCallback(intent)
    }

    private fun handleOAuthCallback(callbackIntent: Intent): Boolean {
        val callback = callbackIntent.data ?: return false
        val pending = getSharedPreferences(OAUTH_PENDING_PREFS, MODE_PRIVATE)
        val provider = pending.getString(KEY_PENDING_PROVIDER, null) ?: return false
        val expectedState = pending.getString(KEY_PENDING_STATE, null) ?: return false
        val verifier = pending.getString(KEY_PENDING_VERIFIER, "").orEmpty()
        val startedAt = pending.getLong(KEY_PENDING_STARTED_AT, 0L)
        val config = OAuthBackendHandler.loadProviderConfig(provider)

        val validRedirect = config != null && matchesRedirect(callback, Uri.parse(config.redirectUri))
        val stateMatches = MessageDigest.isEqual(
            callback.getQueryParameter("state").orEmpty().toByteArray(StandardCharsets.UTF_8),
            expectedState.toByteArray(StandardCharsets.UTF_8)
        )
        val withinTtl = startedAt > 0L &&
            System.currentTimeMillis() - startedAt in 0..OAUTH_FLOW_TTL_MS
        if (!validRedirect || !stateMatches || !withinTtl) {
            Log.w(TAG, "Rejected invalid or expired OAuth callback")
            clearPendingOAuth()
            Toast.makeText(this, "The sign-in response was invalid or expired", Toast.LENGTH_LONG).show()
            return true
        }

        val code = callback.getQueryParameter("code")
        val error = callback.getQueryParameter("error")
        clearPendingOAuth()
        if (error != null || code.isNullOrBlank()) {
            Log.w(TAG, "OAuth provider returned an authorization error")
            Toast.makeText(this, "Sign-in was canceled or denied", Toast.LENGTH_LONG).show()
            return true
        }
        oauthHandler.exchangeAuthorizationCode(provider, code, verifier.ifBlank { null })
        return true
    }

    private fun matchesRedirect(actual: Uri, expected: Uri): Boolean {
        return actual.scheme == expected.scheme &&
            actual.authority == expected.authority &&
            actual.path == expected.path
    }

    private fun clearPendingOAuth() {
        getSharedPreferences(OAUTH_PENDING_PREFS, MODE_PRIVATE).edit().clear().apply()
    }

    private fun randomBase64Url(byteCount: Int): String {
        val bytes = ByteArray(byteCount)
        SecureRandom().nextBytes(bytes)
        return Base64.encodeToString(
            bytes,
            Base64.URL_SAFE or Base64.NO_WRAP or Base64.NO_PADDING
        )
    }

    private fun validateCredentials(email: String, password: String): Boolean {
        val error = when {
            apiKey.isBlank() -> "Firebase authentication is not configured"
            email.length > 254 -> "Email address is too long"
            !Patterns.EMAIL_ADDRESS.matcher(email.trim()).matches() -> "Enter a valid email address"
            password.length < 6 -> "Password must contain at least 6 characters"
            password.length > 128 -> "Password must contain at most 128 characters"
            else -> null
        }
        if (error != null) {
            Toast.makeText(this, error, Toast.LENGTH_SHORT).show()
            return false
        }
        return true
    }

    private fun proceedToDashboard(preview: Boolean = false) {
        startActivity(Intent(this, DashboardActivity::class.java).putExtra("preview_mode", preview))
        finish()
    }

    override fun onDestroy() {
        if (::oauthHandler.isInitialized) oauthHandler.stop()
        executor.shutdownNow()
        super.onDestroy()
    }
}
