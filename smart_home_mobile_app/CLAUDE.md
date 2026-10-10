# CLAUDE.md — smart_home_mobile_app

App Android Java build bằng Gradle (`./gradlew assembleDebug`), package `com.example.smart_home_app`, Firebase Auth + Realtime DB. Không liên quan Soong/AOSP. Bối cảnh chung: `../AGENTS.md`.

- Cấu hình Firebase lấy từ Gradle properties `FIREBASE_APPLICATION_ID`, `FIREBASE_API_KEY`, `FIREBASE_DATABASE_URL`, `FIREBASE_PROJECT_ID` (xem `app/build.gradle`, `FIREBASE_SETUP.md`); `google-services.json` không được dùng. Không commit giá trị thật.
- App và gateway phải dùng cùng một Firebase project/Realtime DB; rules ở `../database.rules.json` và `../firestore.rules`.
- Code chính: `app/src/main/java/com/example/smart_home_mobile_app/` (`firebase/`, `repository/`, `ui/`).
