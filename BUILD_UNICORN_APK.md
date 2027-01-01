# WinCE 6.0 Android Emulator v0.3 — APK 빌드 가이드

## 1. 기본 APK 빌드 (내장 ARM 인터프리터 모드)
1. **Android Studio**에서 `WinCE6AndroidEmulator_v03` 폴더를 엽니다.
2. SDK Manager → **NDK (Side by side)** + **CMake 3.22.1+** 설치.
3. 안드로이드 기기 연결 후 **Run** (또는 `Build → Build APK(s)`).
4. 압축 해제한 `SE.zip` 내용을 기기의 아래 경로에 복사합니다:
   ```
   /Android/data/com.winceemu/files/SE/
   ```
   (`mfcce400.dll`, `iNavi.exe`가 이 폴더 안에 있으면 앱 실행 시 자동 로드됩니다.)

## 2. Unicorn Engine ARMv4T/Thumb 백엔드 활성화
실제 `iNavi.exe` 속도·Thumb 명령어 호환성을 확보하려면 Unicorn을 활성화합니다.
1. Unicorn 소스를 아래 경로에 배치합니다:
   ```
   app/src/main/cpp/third_party/unicorn/
   ```
   (`git clone https://github.com/unicorn-engine/unicorn.git`)
2. `app/build.gradle.kts`에서 `arguments += listOf("-DUSE_UNICORN=ON")`으로 변경합니다.
3. Sync & Rebuild 하면 `unicorn_backend.cpp`가 자동 활성화되어 500개 트램폴린 주소를 `UC_HOOK_CODE`로 후킹합니다.
