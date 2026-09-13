# Bàn giao — app Android `smart_home_mobile_app`

Tài liệu này để dán vào một hội thoại khác. Phần 1–3 là ngữ cảnh bắt buộc phải
đọc trước khi sửa code. Phần 4–6 là 3 việc cần làm.

---

## 1. Dự án & môi trường

- Thư mục: `/home/huynn/smart_home/smart_home_mobile_app`
- **Java + XML thuần (ViewBinding/findViewById), KHÔNG phải Compose, KHÔNG phải Flutter.**
- `namespace = com.example.smart_home_mobile_app` **≠** `applicationId = com.example.smart_home_app`
- `minSdk 24`, `targetSdk 36` → **không có `RenderEffect` (API 31) và `RuntimeShader` (API 33)**.
  Mọi hiệu ứng phải vẽ bằng `Canvas` + `Shader` + `ValueAnimator`.
- Firebase config **không dùng `google-services.json`**; đọc từ 5 property trong
  `gradle.properties` → `BuildConfig` (xem `app/build.gradle` dòng 5–11 và 34–38).
- Thư viện đã có: `firebase-auth:23.1.0`, `firebase-database:21.0.0`,
  `facebook-login:18.3.0`, `androidx.credentials:1.3.0` + `credentials-play-services-auth`,
  `googleid:1.1.1`, `zxing-embedded`, `libvlc`, Material Components.

Lệnh:

```bash
export JAVA_HOME=/usr/lib/jvm/java-21-openjdk-amd64
cd /home/huynn/smart_home/smart_home_mobile_app
./gradlew :app:assembleDebug
adb install -r app/build/outputs/apk/debug/app-debug.apk
adb shell am start -n com.example.smart_home_app/com.example.smart_home_mobile_app.ui.MobileDashboardActivity
```

Lưu ý môi trường:
- `grep` bị proxy sang `rg` → dùng `grep -E`, không dùng `\|`.
- `~/.gradle/gradle.properties` **ghi đè** `gradle.properties` của project. Hiện tại
  file đó chỉ còn pin JDK; **đừng thêm lại key Firebase vào đó** (đã từng gây build lai
  giữa 2 project Firebase). Backup giá trị cũ: `~/.gradle/gradle.properties.bak.1788281305`.
- `res/values/` là **tiếng Việt** (mặc định), `res/values-en/` là tiếng Anh.
  Thêm string mới phải thêm vào **cả hai**.

---

## 2. Ràng buộc bắt buộc (trích nguyên văn `smart_home_mobile_app/CLAUDE.md`)

- Only use APIs, HAL, HIDL/AIDL, library calls that actually exist for the target
  platform and Android version. Never fabricate interfaces.
- IoT protocols (BLE Mesh, UART, SPI, I2C, RTSP, HTTP, MQTT): use only real frame
  formats, function codes, baud rates, and QoS semantics per official specs.
- AOSP System App: Soong only (Android.bp). No Gradle, no build.gradle, no Maven.
  Build via `mm`/`mma`/`m`.
- ONNX Runtime: use only real OrtSession/OrtEnvironment APIs from the .aar in libs/.
- **Never hardcode secrets, Wi-Fi credentials, or API keys in source.** Read from NVS
  (ESP32) or /data/secure/ (AOSP) at runtime.
- SELinux: do not break existing policies in AOSP.
- If you lack verifiable grounding in official docs or actual source code, say
  "I am not sure" rather than asserting something incorrect.

---

## 3. Tình trạng Firebase — ĐỌC KỸ TRƯỚC KHI ĐỘNG VÀO AUTH

### Nguyên nhân gốc đã tìm ra (Google sign-in)

Repo ship sẵn config của project **`smart-home-system-5f4a3` (project number 768486333774)**
— project này **không phải của người dùng**, nó đi kèm bộ source `halovie` được import.
Console Firebase của người dùng chỉ có đúng một project:
**`smart-home-system-e8c91` (project number 1025473699578)**.

Vì client Android (`com.example.smart_home_app` + SHA-1 của keystore debug) không thể
đăng ký trong project của người khác, Play services trả
`UNREGISTERED_ON_API_CONSOLE` → GMS bọc lại thành `[16] Account reauth failed` →
app chỉ nhận được `GetCredentialCancellationException` trống (nên trước đây trông như
"bấm vào không có gì xảy ra").

### Đã làm xong

`smart_home_mobile_app/gradle.properties` đã chuyển hết sang e8c91 (đã build + cài,
xác nhận trong `BuildConfig.java`):

```
FIREBASE_APPLICATION_ID = 1:1025473699578:android:d9478c1c276f870051f343
FIREBASE_API_KEY        = AIzaSyBZMe6k6LJGTGkuTf64ekpau3i8uuh89vM
FIREBASE_DATABASE_URL   = https://smart-home-system-e8c91-default-rtdb.asia-southeast1.firebasedatabase.app
FIREBASE_PROJECT_ID     = smart-home-system-e8c91
GOOGLE_WEB_CLIENT_ID    = 1025473699578-nd7sc9qjb09gorh84v7jl0k9rjmhoq8t.apps.googleusercontent.com
```

`CONFIG_REQUIRED.md` cũng đã sửa lại (trước đó ghi ngược: coi 5f4a3 là active).

Tiến triển đo được: màn chọn tài khoản Google của GMS **đã hiện ra** ("to continue to
**Vibon**" — tên OAuth consent của e8c91), trước đây không hiện gì.

### Còn kẹt — cần người dùng thao tác trên console (code không sửa được)

1. **Thêm SHA-1 vào app Android của project e8c91** (Project settings → Your apps →
   Android app → Add fingerprint). Chưa làm nên chọn tài khoản xong vẫn báo
   `cldi: [8] ... UNREGISTERED_ON_API_CONSOLE` / `cldi: [16] Account reauth failed`.
   - SHA-1: `12:51:7F:44:C6:2D:D1:21:68:89:BD:F1:9B:F6:AA:F8:18:EC:03:7E`
   - SHA-256: `81:42:B3:3E:9D:C3:12:67:69:B5:E3:8F:BD:9E:E0:69:F7:FA:4B:12:5E:57:84:6E:89:87:33:A9:4A:AD:F5:0B`
   - **Kiểm tra trước:** thẻ app Android trong e8c91 phải ghi package
     `com.example.smart_home_app`. Nếu nó ghi `com.example.smart_home_mobile_app`
     (đó là *namespace*, không phải applicationId) thì phải Add app → Android với
     đúng package, nếu không lỗi vẫn y nguyên.
2. **Provider `facebook.com` chưa được bật trên e8c91** (probe trả `OPERATION_NOT_ALLOWED`).
   App ID `1036678002577346` phải nhập vào e8c91, không phải 5f4a3.
   Lỗi "App not active" phía Facebook là do app đang ở chế độ Development — cần
   chuyển sang Live hoặc thêm tài khoản người dùng làm Tester/Developer, và khai báo
   platform Android: package `com.example.smart_home_app`, class
   `com.example.smart_home_mobile_app.ui.MobileDashboardActivity`, key hash
   `ElF/RMYt0SFoib3xm/aq+BjsA34=`.
   (Bug code phía Facebook **đã sửa xong**: dùng overload `ActivityResultRegistryOwner`
   của `logInWithReadPermissions` — xem `LoginFragment.java:108-114`.)
3. **API key `AIzaSyBZMe...89vM` đã bị lộ** (từng commit trong `google-services.json`)
   và vẫn còn sống → nên rotate.
4. **Rules RTDB chưa deploy:** `npx firebase-tools deploy --only database --project smart-home-system-e8c91`
   (không có `.firebaserc` nên bắt buộc truyền `--project`).
5. **Gateway AOSP và firmware ESP32 vẫn trỏ 5f4a3** — `SmartHomeSystem/gradle.properties`
   chưa migrate. Nếu không đổi, điện thoại và gateway nói chuyện với 2 database khác nhau.
6. `CONFIG_REQUIRED.md` §2.1 bước 3 vẫn ghi sai package là `com.example.smart_home_mobile_app`.

> Hệ quả đã báo người dùng: dữ liệu test (home "Nha", room "PhongKhach", device
> "DenPhongKhach") đã bị ghi vào project của người lạ (5f4a3), không migrate được.

---

## 4. VIỆC 1 — Thêm đăng nhập GitHub

### Kiến trúc auth hiện có (đọc trước khi viết)

```
AuthAdapter (interface)      : currentUser(), signIn(), register(), signOut()
FirebaseAuthAdapter (impl)   : + signInWithGoogleIdToken(String, AuthCallback)   :52
                               + signInWithFacebookAccessToken(String, AuthCallback) :56
                               - signInWithCredential(AuthCredential, AuthCallback)   :65
                               + static class Messages ... Messages.from(Context)    :108/:133
AuthCoordinator              : interface ProviderFlow { void start(AuthCallback onResult); }
                               signInWithProvider(ProviderFlow, AuthCallback)  ← lưu SessionStore
SmartHomeAppController       : signInWithGoogle(Activity)              :213
                               signInWithFacebookAccessToken(String)   :236
                               reportAuthFailure(String)               :254
LoginFragment                : google.setOnClickListener(...)          :107
```

`ProviderFlow` chỉ là `void start(AuthCallback)` nên **dùng lại được cho GitHub** dù
GitHub là luồng gắn với Activity chứ không phải token.

### Code cần thêm

1. `FirebaseAuthAdapter`: thêm `signInWithGitHub(Activity activity, AuthCallback cb)`.
   Firebase Auth Android hỗ trợ GitHub qua **generic OAuth provider** (không cần SDK GitHub,
   không cần thêm dependency):

   ```java
   OAuthProvider provider = OAuthProvider.newBuilder("github.com")
           .setScopes(Arrays.asList("read:user", "user:email"))
           .build();
   ```

   - Trước khi start, **phải kiểm tra `auth.getPendingAuthResult()`** — luồng này mở
     Custom Tab nên process có thể bị kill và quay lại; nếu khác `null` thì gắn listener
     vào task đó và **return**, đừng start lần nữa.
   - Nếu `null` → `auth.startActivityForSignInWithProvider(activity, provider)` rồi gắn
     `addOnSuccessListener` / `addOnFailureListener`.
   - Map lỗi qua `Messages` giống 2 provider kia; nhớ case
     `FirebaseAuthUserCollisionException` (GitHub email trùng tài khoản email/password
     đã có) → thông báo tiếng Việt rõ ràng, đừng để rơi vào `errorGeneric`.
   - Xác nhận lại chữ ký API với tài liệu chính thức của `firebase-auth:23.1.0` trước
     khi commit (ràng buộc CLAUDE.md: không bịa API).

2. `SmartHomeAppController`: thêm `signInWithGitHub(Activity activity)` **sao chép cấu
   trúc của `signInWithGoogle(Activity)` ở :213** — set LOADING, gọi
   `authCoordinator.signInWithProvider(onResult -> adapter.signInWithGitHub(activity, onResult), ...)`.

3. `fragment_login.xml`: thêm nút ngay sau `btn_facebook` (dòng ~187):

   ```xml
   <com.google.android.material.button.MaterialButton
       android:id="@+id/btn_github"
       style="@style/LoginOutlineButton"
       android:layout_width="match_parent"
       android:layout_height="54dp"
       android:layout_marginTop="10dp"
       android:text="@string/login_continue_github" />
   ```

4. `LoginFragment.java`: khai báo field, `findViewById(R.id.btn_github)`,
   `github.setOnClickListener(v -> controller.signInWithGitHub(requireActivity()));`,
   và trong `render()` thêm `github.setEnabled(providersEnabled);`.

5. Strings `login_continue_github` vào **cả** `values/strings.xml` (VN) và
   `values-en/strings.xml`.

6. Không cần sửa `AndroidManifest.xml` (Firebase tự mở Custom Tab / trình duyệt).

7. Cập nhật javadoc `AuthCoordinator.java:8` (đang ghi "currently Google").

### Điều kiện phía console (người dùng phải làm, nếu không nút sẽ báo `OPERATION_NOT_ALLOWED`)

- Tạo GitHub OAuth App tại `github.com/settings/developers`, Authorization callback URL:
  `https://smart-home-system-e8c91.firebaseapp.com/__/auth/handler`
- Firebase console (project **e8c91**) → Authentication → Sign-in method → GitHub →
  Enable, dán Client ID + Client Secret.

---

## 5. VIỆC 2 — Xóa nút "Preview UI"

Xóa hết, kể cả string.

**`app/src/main/res/layout/fragment_login.xml`** — xóa 2 block:
- `android:id="@+id/btn_preview"` (dòng ~193–202)
- `android:id="@+id/tv_preview_note"` (dòng ~204–213)

**`app/src/main/java/.../ui/screens/LoginFragment.java`** — xóa các dòng:
- `:40` `private TextView previewNote;`
- `:45` `private MaterialButton preview;`
- `:62` `previewNote = view.findViewById(R.id.tv_preview_note);`
- `:67` `preview = view.findViewById(R.id.btn_preview);`
- `:115` `preview.setOnClickListener(v -> controller.enterPreviewMode());`
- `:117-119` khối `boolean debug = BuildConfig.DEBUG; ...`
- `:180` `preview.setEnabled(!busy);`
- Sau đó import `BuildConfig` (`:16`) có thể thành thừa → xóa nếu không còn dùng.

**Strings** — xóa `login_preview_button`, `login_preview_note` ở `values/strings.xml`
(dòng 36–37) và `values-en/strings.xml` (dòng 33–34).

**`SmartHomeAppController.java`** — sau khi bỏ UI thì toàn bộ chế độ preview thành code
chết. Nên dọn luôn (làm thành commit riêng để dễ review): field `previewMode` `:88`,
và các điểm `:98, :100, :104, :178, :187, :269, :273 (enterPreviewMode), :277, :279,
:285, :337, :376-377, :424-425, :473`; kèm các label `previewHomeName`, `previewEmpty`,
`previewNoAddRoom`, `previewNoDeleteRoom`. Kiểm tra kỹ `:100/:104` — chỗ này chế ra
`home_123` và `AuthUser("uid_preview", "preview@example.com")`.

---

## 6. VIỆC 3 — Đổi "Get Started" thành thanh trượt mở khóa kiểu iPhone 3/4/5

### Yêu cầu nguyên văn của người dùng

> "phần get started ngay khi vừa mở app thì tôi muốn nó là dạng thanh trượt giống như
> mở khóa màn hình điện thoại iphone 3,4,5 khi trượt phải có hiệu ứng bong bóng và trượt
> như trên mặt nước, không còn sử dụng như là nút nhấn nữa."

### Hiện trạng

`app/src/main/java/.../ui/screens/OnboardingFragment.java` (25 dòng, toàn bộ):

```java
public class OnboardingFragment extends Fragment {
    public OnboardingFragment() { super(R.layout.fragment_onboarding); }
    @Override
    public void onViewCreated(@NonNull View view, @Nullable Bundle savedInstanceState) {
        super.onViewCreated(view, savedInstanceState);
        view.findViewById(R.id.get_started_button).setOnClickListener(v ->
                ((MobileDashboardActivity) requireActivity()).navigateToLoginFromOnboarding());
    }
}
```

`app/src/main/res/layout/fragment_onboarding.xml` (111 dòng): root `ConstraintLayout`
nền `#120D09` → `ImageView @+id/onboarding_background` (`@drawable/img_onboarding_home`,
centerCrop) → scrim `View` (`@drawable/bg_onboarding_scrim`) →
`TextView @+id/onboarding_headline` (43sp, `#FFF1E5`, sans-serif-light) →
**`ConstraintLayout @+id/get_started_button`** (cao 69dp, margin 24/24/34dp,
`@drawable/bg_onboarding_glass_selector`, elevation 12dp) chứa icon glass 52dp,
`TextView @+id/get_started_label` (`@string/get_started`, `#F0A84A`, 16sp) và chevron
`›››` (`#F0A84A`, 31sp, letterSpacing -0.12).

`MobileDashboardActivity.java:85` gắn `OnboardingFragment`; `:104`
`navigateToLoginFromOnboarding()` — **giữ nguyên hàm này làm điểm hoàn tất.**

### Cách làm đề xuất

Tạo custom view mới, ví dụ
`app/src/main/java/com/example/smart_home_mobile_app/ui/widget/SlideToUnlockView.java`,
thay thế toàn bộ `@+id/get_started_button` trong layout. Giữ chiều cao 69dp và margin cũ
để không phá bố cục.

**Cấu trúc:** `extends View`, tự vẽ hết trong `onDraw` (rãnh, thumb, chữ, sóng, bong bóng).
Dùng `View` thay vì `ViewGroup` để kiểm soát được thứ tự vẽ của nước/bong bóng.

**Kéo:** `onTouchEvent`
- `ACTION_DOWN`: chỉ nhận nếu chạm trong vùng thumb; `getParent().requestDisallowInterceptTouchEvent(true)`.
- `ACTION_MOVE`: `progress = clamp((x - downX + startOffset) / travel, 0f, 1f)`; `invalidate()`.
- `ACTION_UP/CANCEL`: nếu `progress >= 0.85f` → animate tới 1f rồi gọi listener; ngược lại
  animate về 0f bằng `ValueAnimator` + `DecelerateInterpolator` (cảm giác trôi ngược trên nước).
- Chống bắn 2 lần: cờ `boolean unlocked` — khi đã gọi listener thì bỏ qua mọi touch sau đó.
- Dùng `ViewConfiguration.get(context).getScaledTouchSlop()` để phân biệt kéo với chạm.

**Hiệu ứng "mặt nước"** (minSdk 24 → chỉ Canvas + Shader):
- Một `Path` sóng sin dựng lại mỗi frame: `y = baseY + amp * sin(k*x + phase)`, `phase`
  chạy bằng `ValueAnimator` vô hạn. Biên độ `amp` tăng theo tốc độ kéo → kéo nhanh thì
  nước động mạnh hơn.
- Tô bằng `LinearGradient` (2 lớp sóng lệch pha, alpha khác nhau) để có chiều sâu.
- Vệt sáng loang quanh thumb: `RadialGradient` tâm tại thumb, `PorterDuff.Mode.SRC_ATOP`
  hoặc `Canvas.saveLayer` + clip theo rãnh bo tròn (`RectF` + `addRoundRect`).

**Hiệu ứng bong bóng:**
- Danh sách particle `{x, y, r, vy, wobblePhase, alpha}`, tối đa ~24 cái, tái sử dụng
  object (đừng cấp phát trong `onDraw`).
- Sinh bong bóng ở mép sau thumb khi `progress` tăng, tốc độ sinh tỉ lệ với vận tốc kéo.
- Mỗi frame: `y -= vy`, `x += sin(wobblePhase) * k`, `alpha` giảm dần, `r` phình nhẹ; hết
  alpha thì thu hồi.
- Vẽ bằng `Paint` STROKE mảnh + một chấm sáng nhỏ lệch tâm để ra chất "bong bóng xà phòng".

**Chữ óng ánh (đúng chất iPhone lock screen):**
- `TextPaint` với `LinearGradient` (tối → sáng → tối) + `Matrix.setTranslate` dịch theo
  `ValueAnimator` lặp vô hạn. Chữ mờ dần khi `progress` tăng.

**Vòng đời & hiệu năng:**
- Start animator trong `onAttachedToWindow`, **cancel trong `onDetachedFromWindow`**
  (không thì rò rỉ khi rời fragment).
- Tôn trọng giảm chuyển động: nếu
  `Settings.Global.getFloat(cr, Settings.Global.ANIMATOR_DURATION_SCALE, 1f) == 0f`
  → tắt sóng + bong bóng, chỉ giữ thumb kéo được.

**Trợ năng (bắt buộc, đừng bỏ):**
- `setContentDescription(getString(R.string.get_started_accessibility))`, `setFocusable(true)`.
- Override `performClick()` để gọi cùng listener, và `performAccessibilityAction`
  xử lý `AccessibilityNodeInfo.ACTION_CLICK` — người dùng TalkBack không kéo được.

**Strings:** giữ `get_started_accessibility`; đổi/thêm nhãn cho thanh trượt, ví dụ
`onboarding_slide_hint` ("Trượt để mở khóa" / "slide to unlock") vào **cả** `values/`
và `values-en/`. `get_started` có thể giữ lại nếu nơi khác còn dùng — grep trước khi xóa.

**Kết nối:** trong `OnboardingFragment.onViewCreated`, thay `setOnClickListener` bằng
`slider.setOnUnlockListener(() -> ((MobileDashboardActivity) requireActivity())
.navigateToLoginFromOnboarding());`

### Cách kiểm thử

```bash
adb shell am start -n com.example.smart_home_app/com.example.smart_home_mobile_app.ui.MobileDashboardActivity
adb shell input swipe 200 2620 1200 2620 700    # kéo chậm để thấy sóng + bong bóng
```
Kiểm tra: kéo chưa tới ngưỡng phải trôi ngược về; kéo hết phải chuyển sang màn login đúng
một lần; xoay màn hình không crash; rời fragment không còn animator chạy.

---

## 7. Việc tồn đọng khác (biết để không giẫm chân, chưa cần làm)

- **Yêu cầu A chưa động tới:** thêm `SettingsFragment` + `fragment_settings.xml` nối qua
  `navigateToSettings()`; xin quyền CAMERA runtime trong `QrProvisioningFragment`; đổi
  icon `ic_card` → `ic_qr_scan`; `fragment_account.xml` bị bottom-nav che
  (`paddingBottom >= 112dp`, `clipToPadding="false"`); áp phong cách "penthouse" cho
  `fragment_main.xml`.
- **Bug đang nghi:** tài khoản mới tinh vẫn thấy home cũ `home_-P0XkYLqLRt3uOzJGYSJ`.
  Nghi `repository/HomeIdStore.java:20` dùng SharedPreferences `"mobile_home_ids"` không
  tách theo user.
- **Đã biết, thiết kế sẵn có, xử lý sau:** *"Mật khẩu Wi-Fi nằm plaintext trong
  provisionRequests cho tới khi gateway redact — mọi member của home đọc được. Đây là
  thiết kế sẵn có, rules không sửa được. Nên xử lý sau."*
