# Face Unlock qua BLE — Phase 1 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Webcam laptop nhận diện gương mặt đã đăng ký → ký Face Assertion `fa1` → gửi qua BLE GATT tới ESP32-S3 `node_rfid_finger_print` → node verify độc lập rồi kích relay mở cửa 5 giây, dùng đúng cơ chế relay sẵn có của node.

**Architecture:** Laptop chỉ là *một factor có chữ ký*, không phải lệnh mở cửa. ESP32 giữ challenge, verify HMAC-SHA256 cục bộ, và là nơi duy nhất chạm relay. Trên node có ba module tách bạch: `face_assertion_verify` (thuần, không FreeRTOS/NVS, host-testable), `face_unlock` (task sở hữu challenge + replay cache + relay), `face_gatt` (Bluedroid peripheral, chỉ nhận byte rồi đẩy vào queue). Trên laptop: `ble_protocol` (thuần, host-testable) + `door` (Protocol seam) + `ble_controller` (bleak, chạy asyncio loop trong daemon thread).

**Tech Stack:** ESP-IDF 5.3.2 / Bluedroid GATTS / FreeRTOS / mbedTLS-PSA · C11 + cmake + ctest + OpenSSL (host tests) · Python 3.12 / bleak 3.0.2 / OpenCV / pytest 8.3.4

## Global Constraints

- Spec nguồn: `docs/superpowers/specs/2026-08-08-face-unlock-ble-integration-design.html`. Mọi giá trị dưới đây copy nguyên văn từ spec.
- **Prototype single-factor, KHÔNG production PAD.** `pad_provider: "pose_challenge"`, `pad_version: "prototype"`, `pad_result: "not_run"`. Không bao giờ ghi `"passed"` cho thứ không phải PAD.
- Wire format `fa1` giữ nguyên byte-for-byte. Không thêm/bớt field, không đổi thứ tự key.
- UUID base: `0000XXXX-5348-4453-9a1e-3f7c6b204d81`. Slot `0x0001` service, `0x0002` CHALLENGE, `0x0003` TOKEN, `0x0004` RESULT.
- `controller_id` = `audience_controller_id` = NVS `node_id` = `door_node_1`.
- `issuer_id` = `face-node-laptop`. `key_id` = `face-key-1`.
- TTL assertion tối đa 5 giây; laptop ký với TTL 4 giây. Clock skew tối đa 2 giây.
- Reassembly buffer transport: **1536 byte** (cap trong `face_gatt.c`). Protocol cap: **8192 byte** (kiểm tra độc lập trong `face_assertion_verify.c`). Hai lớp, hai cap — không phải mâu thuẫn.
- MTU: node request `esp_ble_gatt_set_local_mtu(517)`; từ chối phục vụ khi MTU thương lượng < 100.
- Challenge: 16 byte `esp_fill_random`, base64url 22 ký tự, deadline 15 giây theo `esp_timer_get_time()` (monotonic, KHÔNG dùng wall clock), single-use, chỉ nằm trong RAM.
- BEGIN không có COMMIT trong 3 giây → xoá buffer, huỷ challenge.
- Replay cache bounded 8 entry; đầy mà tất cả còn active → từ chối, **không bao giờ evict entry active**.
- Lockout: `CONFIG_ACCESS_FACE_FAIL_LOCKOUT_COUNT` (range 5..10, default 8) lần fail liên tiếp → `esp_ble_gatts_close()` + block 30 giây.
- RESULT characteristic chỉ lộ 7 mã thô: `granted / denied / timeout / too_large / busy / unavailable / error`. 17 giá trị `face_verify_result_t` chỉ đi vào `ESP_LOGW` và audit cục bộ.
- **KHÔNG `ESP_ERROR_CHECK` ở bất kỳ đâu trên face path.** `face_gatt_init()` và `face_unlock_init()` trả `bool`; caller log rồi đi tiếp. RFID và fingerprint không được đi qua một dòng code mới nào.
- Không log: token, `subject_id` đầy đủ, key. Được log: `assertion_id`, reason code, 8 ký tự đầu của hash `sha256:`.
- Assertion key là secret **thứ ba**, độc lập với `auth_key` (ingest HMAC) và `access_auth/hmac_key` (credential hashing). NVS namespace `access_auth`, key `face_hmac_key`, 32 byte.
- Không hardcode secret. Node đọc từ NVS; laptop đọc từ file `chmod 0600`.
- Host C tests: C11, `-Wall -Wextra -Werror`, assert-based, NDEBUG bị strip.
- Python: PEP 8, type annotations đầy đủ, `@dataclass(frozen=True, slots=True)`, dependency pin bằng `==`.
- Coverage 80% áp dụng cho `face_assertion_verify.c`, `face_replay_cache.c`, `face_unlock_policy.c`, `ble_protocol.py`, `door.py`. **KHÔNG** áp dụng cho `face_gatt.c` (Bluedroid callback, chỉ kiểm bằng hardware checklist).
- Không mock thư viện `bleak`. Chỉ test phần thuần sau transport seam.
- Conventional commit. Chỉ commit khi step yêu cầu.

## Hai sai lệch có ý thức so với `docs/FACE_ASSERTION_PROTOCOL.md`

Ghi rõ vào code comment và vào `docs/BLE_UUID_REGISTRY.md`:

1. **Step 14 (bind `subject_id` với factor RFID/fingerprint/PIN cùng transaction) là no-op** trong prototype single-factor này. Không có factor thứ hai để bind.
2. **Transport section của protocol doc bắt buộc TLS 1.2+ cho LAN.** Phase 1 dùng BLE GATT không bonding, nên `subject_id` đi qua sóng ở dạng không mã hoá. HMAC chỉ cho authenticity/integrity. Đây là rủi ro đã chấp nhận cho prototype, thuộc §8 spec.

## Một sửa lỗi so với spec §3.3

Spec §3.3 nói verify fail → map sang `ACCESS_SENSOR_MALFORMED`. **Sai** so với code thật: `src/access_authorization.c` map `MALFORMED`/`MISSING`/`TIMEOUT` → `ACCESS_RESULT_SENSOR_ERROR`, không phải `DENIED`. Chỉ `NO_CREDENTIAL`, `NO_MATCH`, hoặc `CREDENTIAL` + `allowlisted=false` mới ra `DENIED`.

Plan này dùng mapping đúng:
- verify fail (chữ ký sai / cấu trúc sai / challenge sai / replay) → `ACCESS_SENSOR_NO_MATCH` → `ACCESS_RESULT_DENIED`
- thiếu `face_hmac_key`, clock chưa SNTP-sync → `ACCESS_SENSOR_MISSING` → `ACCESS_RESULT_SENSOR_ERROR`
- relay request FAILED → `ACCESS_RESULT_SENSOR_ERROR` (giống `process_fingerprint_attempt`)

## Hai ghi chú build

- `node_rfid_finger_print/src/CMakeLists.txt` dùng `FILE(GLOB_RECURSE app_sources ${CMAKE_SOURCE_DIR}/src/*.*)`, và `REQUIRES` đã có `bt driver esp_timer mbedtls nvs_flash`. **File `.c` mới trong `src/` không cần sửa build file nào.** Chỉ `test/CMakeLists.txt` phải sửa.
- `CONFIG_BT_GATTS_ENABLE=y` đã có sẵn trong `sdkconfig.esp32-s3-devkitc-1:617` (mặc định của ESP-IDF), nhưng **không** có trong `sdkconfig.defaults`. Task 8 thêm nó vào `sdkconfig.defaults` để dependency sống sót khi regenerate sdkconfig.
- `CONFIG_BT_BLUEDROID_PINNED_TO_CORE=0` trong khi `LOCAL_TASK_CORE` là `1`. GATT callback chạy core 0, task `face_unlock` chạy core 1. Bàn giao **bắt buộc** qua FreeRTOS queue; không được chạm state chung ngoài queue.
- Stack task `face_unlock` là **8192**, không phải 4096 như spec §3.3 phác. Lý do: `face_payload_t` (~2.6 KB) + payload decode buffer (2 KB) nằm trên stack của verifier.

---

## File Structure

### Firmware — tạo mới (`node_rfid_finger_print/`)

| File | Trách nhiệm |
|---|---|
| `include/face_assertion_verify.h` / `src/face_assertion_verify.c` | Verifier thuần `fa1`. Không FreeRTOS, không NVS, không clock nội bộ. Trả 1 trong 17 `face_verify_result_t`. |
| `include/face_replay_cache.h` / `src/face_replay_cache.c` | Cache `assertion_id` bounded 8, thuần, không mutex (chỉ một task chạm). |
| `include/face_unlock_policy.h` / `src/face_unlock_policy.c` | Thuần: `face_verify_result_t` → (`access_sensor_status_t`, mã RESULT thô); `score_ppm` → confidence 0..100. |
| `include/access_credential_kind.h` / `src/access_credential_kind.c` | Thuần: `access_credential_kind_t` → tên chuỗi, `NULL` cho kind lạ (fail-closed). |
| `include/face_unlock.h` / `src/face_unlock.c` | Task `face_unlock`: sở hữu challenge, replay cache, assertion key; chạy verify; điều khiển relay; gọi report callback. |
| `include/face_gatt.h` / `src/face_gatt.c` | Bluedroid GATT peripheral + advertising. Callback chỉ ráp buffer rồi `xQueueSend`. |
| `tools/gen_test_vector_header.py` | Sinh `test/face_assertion_vector.h` từ golden vector JSON. |
| `test/face_assertion_vector.h` | Sinh ra, **có commit**. |
| `test/test_access_credential_kind.c` | |
| `test/test_face_assertion.c` | Một test cho mỗi reason code + golden vector + test thứ tự. |
| `test/test_face_replay_cache.c` | |
| `test/test_face_unlock_policy.c` | |

### Firmware — sửa

| File | Sửa gì |
|---|---|
| `include/access_control_pipeline.h` | Thêm `ACCESS_CREDENTIAL_FACE = 2`. |
| `src/access_control_pipeline.c:28-29` | Bỏ ternary hai nhánh, gọi `access_credential_kind_name()`, `NULL` → trả 0. |
| `src/display_ssd1306.c:431-432` | Ternary → `access_credential_kind_display_name()`. |
| `src/main.c:263` | Ternary log → `access_credential_kind_name()`. |
| `src/main.c` `app_main` | `face_unlock_init(face_report)`. |
| `src/main.c` `network_supervisor_task` | `face_gatt_init()` ở **đầu** nhánh `if (s_provisioned)`. |
| `src/Kconfig.projbuild` | 3 symbol `ACCESS_FACE_*`. |
| `sdkconfig.defaults` | `CONFIG_BT_GATTS_ENABLE=y` + 3 default `CONFIG_ACCESS_FACE_*`. |
| `test/CMakeLists.txt` | 4 target mới. |

### Laptop — tạo mới (`secure-face-access-3ddfa/`)

| File | Trách nhiệm |
|---|---|
| `src/face_access/ble_protocol.py` | Thuần: đóng frame BEGIN/CHUNK/COMMIT, giải mã RESULT, lịch backoff. |
| `src/face_access/door.py` | `UnlockRequest`, `DoorController` Protocol, `NullDoorController`, `DoorStatus`. |
| `src/face_access/ble_controller.py` | `BleDoorController`: daemon thread + asyncio + bleak; ký assertion sau khi đọc challenge. |
| `tests/test_ble_protocol.py`, `tests/test_door_controller.py`, `tests/test_config_controller.py`, `tests/test_firmware_vector_header.py` | |

### Laptop — sửa

| File | Sửa gì |
|---|---|
| `src/face_access/face_assertion.py:101,141-142,170-180` | Thêm `allow_prototype_pad: bool = False` (default strict). |
| `src/face_access/config.py` | `ControllerLinkConfig`, `AuthorizationConfig.prototype_profile`, 4 validation, sửa call `AppConfig(...)` positional ở dòng 249-251. |
| `src/face_access/pipeline.py:73-76,178-179` | Cooldown unlock riêng + gọi `door.request_unlock`. |
| `src/face_access/cli.py` | Lệnh `score-probes`; cờ `--controller/--no-controller` cho `run`. |
| `src/face_access/cli.py.orig` | **Xoá.** |
| `config.example.yaml` | Khối `controller_link` + 2 key prototype. |
| `pyproject.toml` | `bleak==3.0.2`. |

### Tài liệu

| File | Trách nhiệm |
|---|---|
| `docs/BLE_UUID_REGISTRY.md` (repo root) | Registry slot UUID toàn dự án + 2 sai lệch có ý thức. |
| `docs/superpowers/plans/2026-08-09-face-unlock-bringup-checklist.md` | 10 mục hardware bring-up. |

---

## Task 1: Credential kind FACE và helper tên kind thuần

Thêm enum value thứ ba hiện đang bị ba chỗ ternary hai nhánh làm hỏng âm thầm. Tách phần đặt tên ra file thuần để cái default fail-closed có thể host-test được.

**Files:**
- Create: `node_rfid_finger_print/include/access_credential_kind.h`
- Create: `node_rfid_finger_print/src/access_credential_kind.c`
- Create: `node_rfid_finger_print/test/test_access_credential_kind.c`
- Modify: `node_rfid_finger_print/include/access_control_pipeline.h:8-12`
- Modify: `node_rfid_finger_print/src/access_control_pipeline.c:28-29`
- Modify: `node_rfid_finger_print/src/display_ssd1306.c:431-432`
- Modify: `node_rfid_finger_print/src/main.c:263`
- Modify: `node_rfid_finger_print/test/CMakeLists.txt`
- Test: `node_rfid_finger_print/test/test_access_credential_kind.c`

**Interfaces:**
- Consumes: `access_credential_kind_t` từ `access_control_pipeline.h`.
- Produces:
  - `ACCESS_CREDENTIAL_FACE = 2` trong `access_credential_kind_t`
  - `const char *access_credential_kind_name(access_credential_kind_t kind);` → `"fingerprint"` / `"rfid"` / `"face"` / `NULL`
  - `const char *access_credential_kind_display_name(access_credential_kind_t kind);` → `"FINGERPRINT"` / `"RFID"` / `"FACE"` / `NULL`

- [ ] **Step 1: Viết header thuần**

Tạo `node_rfid_finger_print/include/access_credential_kind.h`:

```c
#pragma once

#include "access_control_pipeline.h"

/* Tách khỏi access_control_pipeline.c vì file đó include nvs_config.h và không
 * thể build trên host. Nhánh default fail-closed là thứ đáng test nhất, nên nó
 * phải nằm ở nơi ctest với tới được. */

/* Tên dùng cho JSON audit và log. NULL nếu kind không nằm trong enum. */
const char *access_credential_kind_name(access_credential_kind_t kind);

/* Nhãn hoa cho OLED. NULL nếu kind không nằm trong enum. */
const char *access_credential_kind_display_name(access_credential_kind_t kind);
```

- [ ] **Step 2: Viết test thất bại**

Tạo `node_rfid_finger_print/test/test_access_credential_kind.c`:

```c
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "access_credential_kind.h"

static void test_known_kinds_have_names(void)
{
    assert(strcmp(access_credential_kind_name(ACCESS_CREDENTIAL_FINGERPRINT), "fingerprint") == 0);
    assert(strcmp(access_credential_kind_name(ACCESS_CREDENTIAL_RFID), "rfid") == 0);
    assert(strcmp(access_credential_kind_name(ACCESS_CREDENTIAL_FACE), "face") == 0);
}

static void test_known_kinds_have_display_names(void)
{
    assert(strcmp(access_credential_kind_display_name(ACCESS_CREDENTIAL_FINGERPRINT),
            "FINGERPRINT") == 0);
    assert(strcmp(access_credential_kind_display_name(ACCESS_CREDENTIAL_RFID), "RFID") == 0);
    assert(strcmp(access_credential_kind_display_name(ACCESS_CREDENTIAL_FACE), "FACE") == 0);
}

static void test_unknown_kind_is_null(void)
{
    /* Một enum value thứ tư thêm vào sau này phải làm audit từ chối, chứ không
     * được âm thầm bị gán nhãn của kind khác. */
    assert(access_credential_kind_name((access_credential_kind_t)7) == NULL);
    assert(access_credential_kind_display_name((access_credential_kind_t)7) == NULL);
}

int main(void)
{
    test_known_kinds_have_names();
    test_known_kinds_have_display_names();
    test_unknown_kind_is_null();
    printf("access_credential_kind tests passed\n");
    return 0;
}
```

- [ ] **Step 3: Thêm `ACCESS_CREDENTIAL_FACE` vào enum**

Trong `node_rfid_finger_print/include/access_control_pipeline.h`, sửa enum credential kind thành:

```c
typedef enum {
    ACCESS_CREDENTIAL_FINGERPRINT = 0,
    ACCESS_CREDENTIAL_RFID = 1,
    ACCESS_CREDENTIAL_FACE = 2,
} access_credential_kind_t;
```

- [ ] **Step 4: Thêm target ctest**

Thêm vào cuối `node_rfid_finger_print/test/CMakeLists.txt`:

```cmake
add_executable(access_credential_kind_tests
    test_access_credential_kind.c
    ../src/access_credential_kind.c
)
target_include_directories(access_credential_kind_tests PRIVATE ../include)
target_compile_options(access_credential_kind_tests PRIVATE -Wall -Wextra -Werror)
add_test(NAME access_credential_kind_tests COMMAND access_credential_kind_tests)
```

- [ ] **Step 5: Chạy test để xác nhận nó fail**

```bash
cd /home/huynn/smart_home/node_rfid_finger_print
rm -rf /tmp/access-node-tests
cmake -S test -B /tmp/access-node-tests
```

Expected: FAIL — `Cannot find source file: ../src/access_credential_kind.c`

- [ ] **Step 6: Viết implementation**

Tạo `node_rfid_finger_print/src/access_credential_kind.c`:

```c
#include "access_credential_kind.h"

#include <stddef.h>

const char *access_credential_kind_name(access_credential_kind_t kind)
{
    switch (kind) {
    case ACCESS_CREDENTIAL_FINGERPRINT:
        return "fingerprint";
    case ACCESS_CREDENTIAL_RFID:
        return "rfid";
    case ACCESS_CREDENTIAL_FACE:
        return "face";
    }
    /* Không có default trong switch: compiler cảnh báo khi thêm enum value mới.
     * Rơi xuống đây nghĩa là giá trị nằm ngoài enum, và audit phải từ chối. */
    return NULL;
}

const char *access_credential_kind_display_name(access_credential_kind_t kind)
{
    switch (kind) {
    case ACCESS_CREDENTIAL_FINGERPRINT:
        return "FINGERPRINT";
    case ACCESS_CREDENTIAL_RFID:
        return "RFID";
    case ACCESS_CREDENTIAL_FACE:
        return "FACE";
    }
    return NULL;
}
```

- [ ] **Step 7: Chạy test để xác nhận nó pass**

```bash
cd /home/huynn/smart_home/node_rfid_finger_print
rm -rf /tmp/access-node-tests
cmake -S test -B /tmp/access-node-tests
cmake --build /tmp/access-node-tests
ctest --test-dir /tmp/access-node-tests --output-on-failure -R access_credential_kind_tests
```

Expected: `1 tests passed, 0 tests failed out of 1`

- [ ] **Step 8: Thay ternary trong `access_control_pipeline.c`**

Trong `node_rfid_finger_print/src/access_control_pipeline.c`, thêm include:

```c
#include "access_credential_kind.h"
```

Thay hai dòng 28-29:

```c
    const char *kind = attempt->credential_kind == ACCESS_CREDENTIAL_FINGERPRINT
            ? "fingerprint" : "rfid";
```

bằng:

```c
    const char *kind = access_credential_kind_name(attempt->credential_kind);
    if (kind == NULL) {
        /* Kind lạ nghĩa là code gọi đã lệch khỏi enum. Không đoán, không ghi
         * audit sai — trả 0 byte để caller coi như build event thất bại. */
        return 0;
    }
```

- [ ] **Step 9: Thay ternary trong `display_ssd1306.c`**

Trong `node_rfid_finger_print/src/display_ssd1306.c`, thêm include `#include "access_credential_kind.h"` cạnh các include hiện có, rồi thay:

```c
    const char *kind_text =
            kind == ACCESS_CREDENTIAL_RFID ? "RFID" : "FINGERPRINT";
```

bằng:

```c
    const char *kind_text = access_credential_kind_display_name(kind);
    if (kind_text == NULL) {
        kind_text = "UNKNOWN";
    }
```

- [ ] **Step 10: Thay ternary log trong `main.c`**

Trong `node_rfid_finger_print/src/main.c`, thêm `#include "access_credential_kind.h"` cạnh các include hiện có. Tại dòng 263 trong `record_access_attempt`, thay biểu thức ternary `kind == ACCESS_CREDENTIAL_RFID ? "rfid" : "fingerprint"` trong lệnh `ESP_LOGI` bằng:

```c
    const char *kind_name = access_credential_kind_name(kind);
    if (kind_name == NULL) {
        kind_name = "unknown";
    }
```

rồi truyền `kind_name` vào `ESP_LOGI` thay cho ternary.

- [ ] **Step 11: Chạy toàn bộ host tests**

```bash
cd /home/huynn/smart_home/node_rfid_finger_print
ctest --test-dir /tmp/access-node-tests --output-on-failure
```

Expected: tất cả target hiện có + `access_credential_kind_tests` đều pass.

- [ ] **Step 12: Build firmware để chắc ba chỗ sửa vẫn compile**

```bash
cd /home/huynn/smart_home/node_rfid_finger_print
~/.platformio/penv/bin/pio run -e esp32-s3-devkitc-1
```

Expected: `SUCCESS`

- [ ] **Step 13: Commit**

```bash
cd /home/huynn/smart_home
git add node_rfid_finger_print/include/access_credential_kind.h \
        node_rfid_finger_print/src/access_credential_kind.c \
        node_rfid_finger_print/test/test_access_credential_kind.c \
        node_rfid_finger_print/include/access_control_pipeline.h \
        node_rfid_finger_print/src/access_control_pipeline.c \
        node_rfid_finger_print/src/display_ssd1306.c \
        node_rfid_finger_print/src/main.c \
        node_rfid_finger_print/test/CMakeLists.txt
git commit -m "feat: add ACCESS_CREDENTIAL_FACE and fail-closed credential kind naming"
```

---

## Task 2: Sinh header golden test vector và khoá nó lại bằng pytest

Golden vector là mối nối giữa Python signer và C verifier. Nếu hai bên trôi khỏi nhau thì không test nào phát hiện được — trừ test này.

**Files:**
- Create: `node_rfid_finger_print/tools/gen_test_vector_header.py`
- Create: `node_rfid_finger_print/test/face_assertion_vector.h` (sinh ra, có commit)
- Create: `secure-face-access-3ddfa/tests/test_firmware_vector_header.py`
- Test: `secure-face-access-3ddfa/tests/test_firmware_vector_header.py`

**Interfaces:**
- Consumes: `secure-face-access-3ddfa/docs/face_assertion_v1_test_vector.json`
- Produces: macro trong `test/face_assertion_vector.h` —
  `FACE_VECTOR_SECRET`, `FACE_VECTOR_TOKEN`, `FACE_VECTOR_CHALLENGE_ID`, `FACE_VECTOR_NOW_EPOCH`,
  `FACE_VECTOR_ISSUER_ID`, `FACE_VECTOR_AUDIENCE_ID`, `FACE_VECTOR_KEY_ID`,
  `FACE_VECTOR_MODEL_SHA256`, `FACE_VECTOR_CALIBRATION_ID`, `FACE_VECTOR_SUBJECT_ID`,
  `FACE_VECTOR_CAMERA_ID`, `FACE_VECTOR_ASSERTION_ID`, `FACE_VECTOR_SCORE_PPM`,
  `FACE_VECTOR_ISSUED_AT`, `FACE_VECTOR_EXPIRES_AT`

- [ ] **Step 1: Viết generator**

Tạo `node_rfid_finger_print/tools/gen_test_vector_header.py`:

```python
#!/usr/bin/env python3
"""Sinh test/face_assertion_vector.h từ golden Face Assertion v1 test vector.

Vector nằm ở repo Python vì signer tham chiếu ở đó. Firmware phải verify đúng
cùng byte, nên header này được sinh chứ không gõ tay.
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
DEFAULT_VECTOR = REPO_ROOT / "secure-face-access-3ddfa" / "docs" / "face_assertion_v1_test_vector.json"
DEFAULT_HEADER = REPO_ROOT / "node_rfid_finger_print" / "test" / "face_assertion_vector.h"

BANNER = "/* Generated by tools/gen_test_vector_header.py. Do not edit by hand. */"


def _c_string(value: str) -> str:
    escaped = value.replace("\\", "\\\\").replace('"', '\\"')
    if not escaped.isascii():
        raise ValueError("test vector fields must be ASCII")
    return f'"{escaped}"'


def render_header(vector: dict[str, object]) -> str:
    claims = vector["claims"]
    if not isinstance(claims, dict):
        raise ValueError("claims must be an object")
    lines = [
        BANNER,
        "#pragma once",
        "",
        f'#define FACE_VECTOR_SECRET {_c_string(str(vector["secret_ascii"]))}',
        f'#define FACE_VECTOR_TOKEN {_c_string(str(vector["token"]))}',
        f'#define FACE_VECTOR_CHALLENGE_ID {_c_string(str(vector["expected_challenge_id"]))}',
        f'#define FACE_VECTOR_NOW_EPOCH {int(vector["now_epoch"])}',
        f'#define FACE_VECTOR_ISSUER_ID {_c_string(str(claims["issuer_id"]))}',
        f'#define FACE_VECTOR_AUDIENCE_ID {_c_string(str(claims["audience_controller_id"]))}',
        f'#define FACE_VECTOR_KEY_ID {_c_string(str(claims["key_id"]))}',
        f'#define FACE_VECTOR_MODEL_SHA256 {_c_string(str(claims["model_sha256"]))}',
        f'#define FACE_VECTOR_CALIBRATION_ID {_c_string(str(claims["calibration_id"]))}',
        f'#define FACE_VECTOR_SUBJECT_ID {_c_string(str(claims["subject_id"]))}',
        f'#define FACE_VECTOR_CAMERA_ID {_c_string(str(claims["camera_id"]))}',
        f'#define FACE_VECTOR_ASSERTION_ID {_c_string(str(claims["assertion_id"]))}',
        f'#define FACE_VECTOR_SCORE_PPM {int(claims["score_ppm"])}',
        f'#define FACE_VECTOR_ISSUED_AT {int(claims["issued_at_epoch"])}',
        f'#define FACE_VECTOR_EXPIRES_AT {int(claims["expires_at_epoch"])}',
        "",
    ]
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--vector", type=Path, default=DEFAULT_VECTOR)
    parser.add_argument("--output", type=Path, default=DEFAULT_HEADER)
    args = parser.parse_args()

    vector = json.loads(args.vector.read_text(encoding="utf-8"))
    args.output.write_text(render_header(vector), encoding="utf-8")
    print(f"wrote {args.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
```

- [ ] **Step 2: Viết test pytest thất bại**

Tạo `secure-face-access-3ddfa/tests/test_firmware_vector_header.py`:

```python
from __future__ import annotations

import importlib.util
import json
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[2]
NODE_ROOT = REPO_ROOT / "node_rfid_finger_print"
GENERATOR = NODE_ROOT / "tools" / "gen_test_vector_header.py"
HEADER = NODE_ROOT / "test" / "face_assertion_vector.h"
VECTOR = REPO_ROOT / "secure-face-access-3ddfa" / "docs" / "face_assertion_v1_test_vector.json"


def _load_generator():
    spec = importlib.util.spec_from_file_location("gen_test_vector_header", GENERATOR)
    assert spec is not None and spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


@pytest.mark.skipif(not NODE_ROOT.is_dir(), reason="firmware tree is not checked out")
def test_committed_firmware_header_matches_golden_vector() -> None:
    # Header đã commit là thứ ctest thực sự compile. Nếu golden vector đổi mà
    # header không được sinh lại, C verifier sẽ test một token đã chết.
    generator = _load_generator()
    vector = json.loads(VECTOR.read_text(encoding="utf-8"))
    assert HEADER.read_text(encoding="utf-8") == generator.render_header(vector)


@pytest.mark.skipif(not NODE_ROOT.is_dir(), reason="firmware tree is not checked out")
def test_generated_token_is_the_signed_token() -> None:
    vector = json.loads(VECTOR.read_text(encoding="utf-8"))
    header = HEADER.read_text(encoding="utf-8")
    assert f'#define FACE_VECTOR_TOKEN "{vector["token"]}"' in header
```

- [ ] **Step 3: Chạy test để xác nhận nó fail**

```bash
cd /home/huynn/smart_home/secure-face-access-3ddfa
python -m pytest tests/test_firmware_vector_header.py -v
```

Expected: FAIL với `FileNotFoundError` cho `test/face_assertion_vector.h`

- [ ] **Step 4: Sinh header**

```bash
cd /home/huynn/smart_home/node_rfid_finger_print
python3 tools/gen_test_vector_header.py
```

Expected: `wrote /home/huynn/smart_home/node_rfid_finger_print/test/face_assertion_vector.h`

- [ ] **Step 5: Chạy test để xác nhận nó pass**

```bash
cd /home/huynn/smart_home/secure-face-access-3ddfa
python -m pytest tests/test_firmware_vector_header.py -v
```

Expected: `2 passed`

- [ ] **Step 6: Commit**

```bash
cd /home/huynn/smart_home
git add node_rfid_finger_print/tools/gen_test_vector_header.py \
        node_rfid_finger_print/test/face_assertion_vector.h \
        secure-face-access-3ddfa/tests/test_firmware_vector_header.py
git commit -m "test: generate and pin the firmware golden Face Assertion vector header"
```

---

## Task 3: Verifier phần 1 — kích thước, segment, prefix, base64url, schema

Steps 1-4 của verification order. Verifier là hàm thuần: không FreeRTOS, không NVS, không đọc clock. Toàn bộ input đi qua `face_verify_params_t`.

**Files:**
- Create: `node_rfid_finger_print/include/face_assertion_verify.h`
- Create: `node_rfid_finger_print/src/face_assertion_verify.c`
- Create: `node_rfid_finger_print/test/test_face_assertion.c`
- Modify: `node_rfid_finger_print/test/CMakeLists.txt`
- Test: `node_rfid_finger_print/test/test_face_assertion.c`

**Interfaces:**
- Consumes: macro từ `test/face_assertion_vector.h` (Task 2).
- Produces:
  - `face_verify_result_t` — 17 giá trị
  - `face_verify_params_t`, `face_verify_claims_t`
  - `face_verify_result_t face_assertion_verify(const char *token, size_t token_len, const face_verify_params_t *params, face_verify_claims_t *out_claims);`
  - `const char *face_verify_result_name(face_verify_result_t result);`

- [ ] **Step 1: Viết header đầy đủ**

Tạo `node_rfid_finger_print/include/face_assertion_verify.h`:

```c
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Verifier Face Assertion v1 ("fa1").
 *
 * Thuần theo đúng nghĩa: không đọc clock, không đọc NVS, không dùng FreeRTOS.
 * Mọi thứ verifier cần đến từ face_verify_params_t. Nhờ vậy toàn bộ 17 nhánh
 * fail-closed chạy được dưới ctest trên host.
 *
 * Normative reference: secure-face-access-3ddfa/docs/FACE_ASSERTION_PROTOCOL.md
 *
 * Sai lệch có ý thức trong Phase 1:
 *  - Step 14 (bind subject_id với factor RFID/fingerprint/PIN cùng transaction)
 *    là no-op: prototype này chỉ có một factor.
 *  - Transport là BLE GATT không bonding, không TLS. HMAC chỉ bảo đảm
 *    authenticity/integrity; subject_id đi qua sóng không mã hoá.
 */

#define FACE_ASSERTION_PREFIX "fa1"

/* Cap của protocol. Transport có cap riêng, nhỏ hơn, trong face_gatt.c.
 * Verifier không được giả định caller đã lọc. */
#define FACE_ASSERTION_MAX_TOKEN_BYTES 8192
#define FACE_ASSERTION_MAX_PAYLOAD_BYTES 2048

#define FACE_ASSERTION_IDENTIFIER_MAX 128
#define FACE_ASSERTION_UUID_LEN 36
#define FACE_ASSERTION_SHA256_HEX_LEN 64
#define FACE_ASSERTION_CHALLENGE_MIN 22
#define FACE_ASSERTION_CHALLENGE_MAX 128
#define FACE_ASSERTION_MIN_KEY_BYTES 32
#define FACE_ASSERTION_SIGNATURE_BYTES 32

/* Reason code ánh xạ 1:1 sang step của protocol. Các giá trị này chỉ dùng cho
 * log và audit cục bộ; RESULT characteristic chỉ lộ 7 mã thô. */
typedef enum {
    FACE_VERIFY_OK = 0,
    FACE_VERIFY_ERR_SIZE,        /* step 1 */
    FACE_VERIFY_ERR_SEGMENTS,    /* step 1 */
    FACE_VERIFY_ERR_PREFIX,      /* step 2 */
    FACE_VERIFY_ERR_BASE64,      /* step 3 */
    FACE_VERIFY_ERR_SCHEMA,      /* step 4 */
    FACE_VERIFY_ERR_UNKNOWN_KEY, /* step 5 */
    FACE_VERIFY_ERR_SIGNATURE,   /* step 6 */
    FACE_VERIFY_ERR_ISSUER,      /* step 7 */
    FACE_VERIFY_ERR_AUDIENCE,    /* step 7 */
    FACE_VERIFY_ERR_CHALLENGE,   /* step 8 */
    FACE_VERIFY_ERR_EXPIRED,     /* step 9 */
    FACE_VERIFY_ERR_SKEW,        /* step 9 */
    FACE_VERIFY_ERR_MODEL,       /* step 10 */
    FACE_VERIFY_ERR_CALIBRATION, /* step 10 */
    FACE_VERIFY_ERR_CLAIMS,      /* step 11 */
    FACE_VERIFY_ERR_PAD,         /* step 11 */
} face_verify_result_t;

typedef struct {
    const uint8_t *key;                        /* HMAC secret, >= 32 byte */
    size_t key_len;
    const char *expected_key_id;               /* allowlist một phần tử */
    const char *expected_issuer_id;
    const char *expected_audience_controller_id;
    const char *active_challenge_id;           /* base64url, NUL-terminated */
    const char *expected_model_sha256;         /* 64 hex thường */
    const char *expected_calibration_id;       /* UUID thường canonical */
    int64_t now_epoch_s;                       /* caller cấp; verifier không đọc clock */
    uint32_t maximum_ttl_seconds;              /* 5 */
    uint32_t maximum_clock_skew_seconds;       /* 2 */
    /* true chỉ khi CONFIG_ACCESS_FACE_PROTOTYPE_NO_PAD bật. Khi đó
     * pad_result="not_run" được chấp nhận. "failed" vẫn luôn bị từ chối. */
    bool allow_prototype_pad;
} face_verify_params_t;

typedef struct {
    char assertion_id[FACE_ASSERTION_UUID_LEN + 1];
    char subject_id[FACE_ASSERTION_IDENTIFIER_MAX + 1];
    char camera_id[FACE_ASSERTION_IDENTIFIER_MAX + 1];
    uint32_t score_ppm;
    int64_t issued_at_epoch;
    int64_t expires_at_epoch;
    bool pad_ran;                              /* false khi pad_result="not_run" */
} face_verify_claims_t;

/* out_claims chỉ có nghĩa khi trả FACE_VERIFY_OK. Ở mọi nhánh khác nội dung của
 * nó không xác định và caller không được đọc. */
face_verify_result_t face_assertion_verify(const char *token, size_t token_len,
                                           const face_verify_params_t *params,
                                           face_verify_claims_t *out_claims);

/* Chuỗi ngắn cho ESP_LOGW và audit cục bộ. Không bao giờ trả NULL. */
const char *face_verify_result_name(face_verify_result_t result);
```

- [ ] **Step 2: Viết test thất bại cho steps 1-4**

Tạo `node_rfid_finger_print/test/test_face_assertion.c`:

```c
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include <openssl/evp.h>
#include <openssl/hmac.h>

#include "face_assertion_verify.h"
#include "face_assertion_vector.h"

#define DEFAULT_AGGREGATION "max_template_per_identity"
#define DEFAULT_FACTOR "face"
#define DEFAULT_RESULT "accepted"
#define DEFAULT_PAD_RESULT "passed"

/* ---- helper: ký một payload tuỳ ý bằng đúng secret của golden vector ----
 * Tests cần token hợp lệ chữ ký nhưng sai nội dung, vì step 6 chạy trước step
 * 9-11. Không có helper này thì không thể chạm tới các nhánh đó. */

static size_t b64url_encode(const uint8_t *data, size_t len, char *out, size_t out_size)
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    size_t written = 0;
    uint32_t accumulator = 0;
    int bits = 0;
    for (size_t i = 0; i < len; i++) {
        accumulator = (accumulator << 8) | data[i];
        bits += 8;
        while (bits >= 6) {
            bits -= 6;
            assert(written + 1 < out_size);
            out[written++] = alphabet[(accumulator >> bits) & 0x3Fu];
        }
    }
    if (bits > 0) {
        assert(written + 1 < out_size);
        out[written++] = alphabet[(accumulator << (6 - bits)) & 0x3Fu];
    }
    out[written] = '\0';
    return written;
}

static void sign_payload(const char *payload_json, char *out_token, size_t out_size)
{
    char payload_segment[4096];
    b64url_encode((const uint8_t *)payload_json, strlen(payload_json),
            payload_segment, sizeof payload_segment);

    char signing_input[4200];
    int signing_len = snprintf(signing_input, sizeof signing_input, "fa1.%s", payload_segment);
    assert(signing_len > 0 && (size_t)signing_len < sizeof signing_input);

    unsigned char mac[32];
    unsigned int mac_len = 0;
    const unsigned char *computed = HMAC(EVP_sha256(),
            FACE_VECTOR_SECRET, (int)strlen(FACE_VECTOR_SECRET),
            (const unsigned char *)signing_input, (size_t)signing_len, mac, &mac_len);
    assert(computed != NULL && mac_len == sizeof mac);

    char signature_segment[64];
    b64url_encode(mac, sizeof mac, signature_segment, sizeof signature_segment);

    int token_len = snprintf(out_token, out_size, "%s.%s", signing_input, signature_segment);
    assert(token_len > 0 && (size_t)token_len < out_size);
}

static void format_payload(char *out, size_t out_size,
                           const char *aggregation, const char *factor,
                           const char *result, const char *pad_result,
                           long long issued_at, long long expires_at,
                           unsigned long score_ppm)
{
    int written = snprintf(out, out_size,
            "{\"aggregation\":\"%s\""
            ",\"assertion_id\":\"" FACE_VECTOR_ASSERTION_ID "\""
            ",\"audience_controller_id\":\"" FACE_VECTOR_AUDIENCE_ID "\""
            ",\"calibration_id\":\"" FACE_VECTOR_CALIBRATION_ID "\""
            ",\"camera_id\":\"" FACE_VECTOR_CAMERA_ID "\""
            ",\"challenge_id\":\"" FACE_VECTOR_CHALLENGE_ID "\""
            ",\"expires_at_epoch\":%lld"
            ",\"factor\":\"%s\""
            ",\"issued_at_epoch\":%lld"
            ",\"issuer_id\":\"" FACE_VECTOR_ISSUER_ID "\""
            ",\"key_id\":\"" FACE_VECTOR_KEY_ID "\""
            ",\"model_name\":\"sface\""
            ",\"model_sha256\":\"" FACE_VECTOR_MODEL_SHA256 "\""
            ",\"model_version\":\"2021dec\""
            ",\"pad_provider\":\"production-pad\""
            ",\"pad_result\":\"%s\""
            ",\"pad_version\":\"1.0.0\""
            ",\"result\":\"%s\""
            ",\"score_ppm\":%lu"
            ",\"subject_id\":\"" FACE_VECTOR_SUBJECT_ID "\""
            ",\"version\":1}",
            aggregation, expires_at, factor, issued_at, pad_result, result, score_ppm);
    assert(written > 0 && (size_t)written < out_size);
}

static void default_payload(char *out, size_t out_size)
{
    format_payload(out, out_size, DEFAULT_AGGREGATION, DEFAULT_FACTOR, DEFAULT_RESULT,
            DEFAULT_PAD_RESULT, FACE_VECTOR_ISSUED_AT, FACE_VECTOR_EXPIRES_AT,
            FACE_VECTOR_SCORE_PPM);
}

static void default_params(face_verify_params_t *params)
{
    memset(params, 0, sizeof *params);
    params->key = (const uint8_t *)FACE_VECTOR_SECRET;
    params->key_len = strlen(FACE_VECTOR_SECRET);
    params->expected_key_id = FACE_VECTOR_KEY_ID;
    params->expected_issuer_id = FACE_VECTOR_ISSUER_ID;
    params->expected_audience_controller_id = FACE_VECTOR_AUDIENCE_ID;
    params->active_challenge_id = FACE_VECTOR_CHALLENGE_ID;
    params->expected_model_sha256 = FACE_VECTOR_MODEL_SHA256;
    params->expected_calibration_id = FACE_VECTOR_CALIBRATION_ID;
    params->now_epoch_s = FACE_VECTOR_NOW_EPOCH;
    params->maximum_ttl_seconds = 5;
    params->maximum_clock_skew_seconds = 2;
    params->allow_prototype_pad = false;
}

static face_verify_result_t verify_token(const char *token)
{
    face_verify_params_t params;
    face_verify_claims_t claims;
    default_params(&params);
    return face_assertion_verify(token, strlen(token), &params, &claims);
}

static face_verify_result_t verify_payload(const char *payload_json)
{
    char token[8192];
    sign_payload(payload_json, token, sizeof token);
    return verify_token(token);
}

/* ---- steps 1-4 ---- */

static void test_golden_vector_verifies(void)
{
    /* Token này do signer Python sinh. Nếu nó không pass thì C verifier và
     * Python signer đã lệch nhau, bất kể mọi test khác nói gì. */
    face_verify_params_t params;
    face_verify_claims_t claims;
    default_params(&params);
    memset(&claims, 0, sizeof claims);
    assert(face_assertion_verify(FACE_VECTOR_TOKEN, strlen(FACE_VECTOR_TOKEN),
            &params, &claims) == FACE_VERIFY_OK);
    assert(strcmp(claims.subject_id, FACE_VECTOR_SUBJECT_ID) == 0);
    assert(strcmp(claims.assertion_id, FACE_VECTOR_ASSERTION_ID) == 0);
    assert(strcmp(claims.camera_id, FACE_VECTOR_CAMERA_ID) == 0);
    assert(claims.score_ppm == FACE_VECTOR_SCORE_PPM);
    assert(claims.issued_at_epoch == FACE_VECTOR_ISSUED_AT);
    assert(claims.expires_at_epoch == FACE_VECTOR_EXPIRES_AT);
    assert(claims.pad_ran);
}

static void test_locally_signed_default_payload_verifies(void)
{
    /* Chứng minh helper sign_payload khớp signer Python, nếu không thì mọi
     * test dựa trên nó đều vô nghĩa. */
    char payload[2048];
    default_payload(payload, sizeof payload);
    assert(verify_payload(payload) == FACE_VERIFY_OK);
}

static void test_size_limits(void)
{
    face_verify_params_t params;
    face_verify_claims_t claims;
    default_params(&params);

    assert(face_assertion_verify("", 0, &params, &claims) == FACE_VERIFY_ERR_SIZE);
    assert(face_assertion_verify(NULL, 10, &params, &claims) == FACE_VERIFY_ERR_SIZE);

    static char oversized[FACE_ASSERTION_MAX_TOKEN_BYTES + 64];
    memset(oversized, 'A', sizeof oversized - 1);
    oversized[sizeof oversized - 1] = '\0';
    assert(face_assertion_verify(oversized, sizeof oversized - 1, &params, &claims)
            == FACE_VERIFY_ERR_SIZE);

    /* NUL nhúng giữa token: transport là byte, không phải chuỗi C. */
    char embedded[16] = { 'f', 'a', '1', '.', 'a', '\0', 'b', '.', 'c' };
    assert(face_assertion_verify(embedded, 9, &params, &claims) == FACE_VERIFY_ERR_SIZE);
}

static void test_segment_count(void)
{
    assert(verify_token("fa1") == FACE_VERIFY_ERR_SEGMENTS);
    assert(verify_token("fa1.abc") == FACE_VERIFY_ERR_SEGMENTS);
    assert(verify_token("fa1.abc.def.ghi") == FACE_VERIFY_ERR_SEGMENTS);
    assert(verify_token("fa1..def") == FACE_VERIFY_ERR_SEGMENTS);
    assert(verify_token("fa1.abc.") == FACE_VERIFY_ERR_SEGMENTS);
}

static void test_prefix_downgrade_is_refused(void)
{
    assert(verify_token("fa2.abc.def") == FACE_VERIFY_ERR_PREFIX);
    assert(verify_token("FA1.abc.def") == FACE_VERIFY_ERR_PREFIX);
    assert(verify_token(".abc.def") == FACE_VERIFY_ERR_PREFIX);
}

static void test_non_canonical_base64_is_refused(void)
{
    char payload[2048];
    char token[8192];
    default_payload(payload, sizeof payload);
    sign_payload(payload, token, sizeof token);

    char broken[8192];
    snprintf(broken, sizeof broken, "%s", token);
    char *first_dot = strchr(broken, '.');
    assert(first_dot != NULL);
    first_dot[1] = '!';                        /* ký tự ngoài bảng base64url */
    assert(verify_token(broken) == FACE_VERIFY_ERR_BASE64);

    /* Padding '=' không được phép ở dạng canonical không padding. */
    snprintf(broken, sizeof broken, "%s", token);
    first_dot = strchr(broken, '.');
    first_dot[1] = '=';
    assert(verify_token(broken) == FACE_VERIFY_ERR_BASE64);
}

static void test_schema_rejects_missing_extra_and_misordered_keys(void)
{
    /* Thiếu "camera_id". */
    assert(verify_payload(
            "{\"aggregation\":\"" DEFAULT_AGGREGATION "\""
            ",\"assertion_id\":\"" FACE_VECTOR_ASSERTION_ID "\""
            ",\"audience_controller_id\":\"" FACE_VECTOR_AUDIENCE_ID "\""
            ",\"calibration_id\":\"" FACE_VECTOR_CALIBRATION_ID "\""
            ",\"challenge_id\":\"" FACE_VECTOR_CHALLENGE_ID "\""
            ",\"version\":1}") == FACE_VERIFY_ERR_SCHEMA);

    /* Thừa key ở cuối. */
    char payload[2048];
    char extended[2200];
    default_payload(payload, sizeof payload);
    payload[strlen(payload) - 1] = '\0';       /* bỏ '}' */
    snprintf(extended, sizeof extended, "%s,\"zzz_extra\":1}", payload);
    assert(verify_payload(extended) == FACE_VERIFY_ERR_SCHEMA);

    /* Sai thứ tự: version đứng trước aggregation. */
    assert(verify_payload("{\"version\":1,\"aggregation\":\"" DEFAULT_AGGREGATION "\"}")
            == FACE_VERIFY_ERR_SCHEMA);

    /* Rác bám đuôi sau '}'. */
    default_payload(payload, sizeof payload);
    snprintf(extended, sizeof extended, "%s ", payload);
    assert(verify_payload(extended) == FACE_VERIFY_ERR_SCHEMA);
}

static void test_schema_rejects_bad_types_and_ranges(void)
{
    char payload[2048];

    /* score_ppm vượt 1000000. */
    format_payload(payload, sizeof payload, DEFAULT_AGGREGATION, DEFAULT_FACTOR,
            DEFAULT_RESULT, DEFAULT_PAD_RESULT, FACE_VECTOR_ISSUED_AT,
            FACE_VECTOR_EXPIRES_AT, 1000001UL);
    assert(verify_payload(payload) == FACE_VERIFY_ERR_SCHEMA);

    /* expires_at <= issued_at. */
    format_payload(payload, sizeof payload, DEFAULT_AGGREGATION, DEFAULT_FACTOR,
            DEFAULT_RESULT, DEFAULT_PAD_RESULT, FACE_VECTOR_ISSUED_AT,
            FACE_VECTOR_ISSUED_AT, FACE_VECTOR_SCORE_PPM);
    assert(verify_payload(payload) == FACE_VERIFY_ERR_SCHEMA);

    /* TTL vượt maximum_ttl_seconds. */
    format_payload(payload, sizeof payload, DEFAULT_AGGREGATION, DEFAULT_FACTOR,
            DEFAULT_RESULT, DEFAULT_PAD_RESULT, FACE_VECTOR_ISSUED_AT,
            FACE_VECTOR_ISSUED_AT + 6, FACE_VECTOR_SCORE_PPM);
    assert(verify_payload(payload) == FACE_VERIFY_ERR_SCHEMA);

    /* version khác 1. */
    assert(verify_payload(
            "{\"aggregation\":\"" DEFAULT_AGGREGATION "\""
            ",\"version\":2}") == FACE_VERIFY_ERR_SCHEMA);

    /* score_ppm là chuỗi thay vì integer. */
    assert(verify_payload(
            "{\"aggregation\":\"" DEFAULT_AGGREGATION "\""
            ",\"assertion_id\":\"" FACE_VECTOR_ASSERTION_ID "\""
            ",\"audience_controller_id\":\"" FACE_VECTOR_AUDIENCE_ID "\""
            ",\"calibration_id\":\"" FACE_VECTOR_CALIBRATION_ID "\""
            ",\"camera_id\":\"" FACE_VECTOR_CAMERA_ID "\""
            ",\"challenge_id\":\"" FACE_VECTOR_CHALLENGE_ID "\""
            ",\"expires_at_epoch\":1005"
            ",\"factor\":\"face\""
            ",\"issued_at_epoch\":1000"
            ",\"issuer_id\":\"" FACE_VECTOR_ISSUER_ID "\""
            ",\"key_id\":\"" FACE_VECTOR_KEY_ID "\""
            ",\"model_name\":\"sface\""
            ",\"model_sha256\":\"" FACE_VECTOR_MODEL_SHA256 "\""
            ",\"model_version\":\"2021dec\""
            ",\"pad_provider\":\"production-pad\""
            ",\"pad_result\":\"passed\""
            ",\"pad_version\":\"1.0.0\""
            ",\"result\":\"accepted\""
            ",\"score_ppm\":\"812345\""
            ",\"subject_id\":\"" FACE_VECTOR_SUBJECT_ID "\""
            ",\"version\":1}") == FACE_VERIFY_ERR_SCHEMA);
}

static void test_result_names_are_never_null(void)
{
    for (int value = FACE_VERIFY_OK; value <= FACE_VERIFY_ERR_PAD; value++) {
        const char *name = face_verify_result_name((face_verify_result_t)value);
        assert(name != NULL && name[0] != '\0');
    }
    assert(face_verify_result_name((face_verify_result_t)999) != NULL);
}

int main(void)
{
    test_golden_vector_verifies();
    test_locally_signed_default_payload_verifies();
    test_size_limits();
    test_segment_count();
    test_prefix_downgrade_is_refused();
    test_non_canonical_base64_is_refused();
    test_schema_rejects_missing_extra_and_misordered_keys();
    test_schema_rejects_bad_types_and_ranges();
    test_result_names_are_never_null();
    printf("face_assertion tests passed\n");
    return 0;
}
```

- [ ] **Step 3: Thêm target ctest**

Thêm vào cuối `node_rfid_finger_print/test/CMakeLists.txt`:

```cmake
add_executable(face_assertion_tests
    test_face_assertion.c
    ../src/face_assertion_verify.c
)
target_include_directories(face_assertion_tests PRIVATE ../include)
target_link_libraries(face_assertion_tests PRIVATE OpenSSL::Crypto)
target_compile_options(face_assertion_tests PRIVATE -Wall -Wextra -Werror)
add_test(NAME face_assertion_tests COMMAND face_assertion_tests)
```

- [ ] **Step 4: Chạy để xác nhận nó fail**

```bash
cd /home/huynn/smart_home/node_rfid_finger_print
rm -rf /tmp/access-node-tests
cmake -S test -B /tmp/access-node-tests
```

Expected: FAIL — `Cannot find source file: ../src/face_assertion_verify.c`

- [ ] **Step 5: Viết implementation steps 1-4**

Tạo `node_rfid_finger_print/src/face_assertion_verify.c`:

```c
#include "face_assertion_verify.h"

#include <string.h>

/* ---------- constant-time primitives ---------- */

/* Cùng idiom tích luỹ như constant_time_equal trong access_authorization.c.
 * volatile để trình tối ưu không biến vòng lặp thành early-exit. */
static int ct_memcmp(const void *left, const void *right, size_t length)
{
    const volatile unsigned char *lhs = (const volatile unsigned char *)left;
    const volatile unsigned char *rhs = (const volatile unsigned char *)right;
    unsigned char difference = 0;
    for (size_t i = 0; i < length; i++) {
        difference |= (unsigned char)(lhs[i] ^ rhs[i]);
    }
    return difference;
}

static bool ct_string_equal(const char *left, const char *right)
{
    if (left == NULL || right == NULL) {
        return false;
    }
    size_t left_len = strlen(left);
    if (left_len != strlen(right)) {
        return false;
    }
    return ct_memcmp(left, right, left_len) == 0;
}

/* ---------- base64url ---------- */

static int b64url_value(char character)
{
    if (character >= 'A' && character <= 'Z') {
        return character - 'A';
    }
    if (character >= 'a' && character <= 'z') {
        return character - 'a' + 26;
    }
    if (character >= '0' && character <= '9') {
        return character - '0' + 52;
    }
    if (character == '-') {
        return 62;
    }
    if (character == '_') {
        return 63;
    }
    return -1;
}

static bool b64url_decode(const char *input, size_t input_len,
                          uint8_t *out, size_t out_capacity, size_t *out_len)
{
    if (input_len == 0 || input_len % 4 == 1) {
        return false;
    }
    size_t decoded_len = input_len / 4 * 3;
    if (input_len % 4 == 2) {
        decoded_len += 1;
    } else if (input_len % 4 == 3) {
        decoded_len += 2;
    }
    if (decoded_len > out_capacity) {
        return false;
    }

    uint32_t accumulator = 0;
    int bits = 0;
    size_t written = 0;
    for (size_t i = 0; i < input_len; i++) {
        int value = b64url_value(input[i]);
        if (value < 0) {
            return false;
        }
        accumulator = (accumulator << 6) | (uint32_t)value;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out[written++] = (uint8_t)((accumulator >> bits) & 0xFFu);
        }
    }
    /* Bit thừa của ký tự cuối phải bằng 0. Nếu không, hai chuỗi khác nhau
     * decode ra cùng byte và chữ ký mất tính duy nhất. */
    if (bits > 0 && (accumulator & ((1u << bits) - 1u)) != 0u) {
        return false;
    }
    *out_len = written;
    return true;
}

/* ---------- field validators ---------- */

static bool is_identifier(const char *value)
{
    size_t length = strlen(value);
    if (length == 0 || length > FACE_ASSERTION_IDENTIFIER_MAX) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        char character = value[i];
        bool allowed = (character >= 'A' && character <= 'Z')
                || (character >= 'a' && character <= 'z')
                || (character >= '0' && character <= '9')
                || character == '.' || character == '_'
                || character == ':' || character == '-';
        if (!allowed) {
            return false;
        }
    }
    return true;
}

static bool is_lowercase_hex(const char *value, size_t expected_length)
{
    if (strlen(value) != expected_length) {
        return false;
    }
    for (size_t i = 0; i < expected_length; i++) {
        char character = value[i];
        if (!((character >= '0' && character <= '9')
                || (character >= 'a' && character <= 'f'))) {
            return false;
        }
    }
    return true;
}

static bool is_canonical_uuid(const char *value)
{
    if (strlen(value) != FACE_ASSERTION_UUID_LEN) {
        return false;
    }
    for (size_t i = 0; i < FACE_ASSERTION_UUID_LEN; i++) {
        char character = value[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (character != '-') {
                return false;
            }
        } else if (!((character >= '0' && character <= '9')
                || (character >= 'a' && character <= 'f'))) {
            return false;
        }
    }
    return true;
}

static bool is_challenge_id(const char *value)
{
    size_t length = strlen(value);
    if (length < FACE_ASSERTION_CHALLENGE_MIN || length > FACE_ASSERTION_CHALLENGE_MAX) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        if (b64url_value(value[i]) < 0) {
            return false;
        }
    }
    return true;
}

/* ---------- JSON scanner ----------
 *
 * Schema là closed-world, 21 field, key sort tăng dần, không lồng nhau, không
 * whitespace (signer dùng separators=(",",":")). Quét theo thứ tự cố định vì
 * vậy tự khắc từ chối thiếu key, thừa key, trùng key và sai thứ tự — mà không
 * cần parser cấp phát heap nào đứng trước bước verify chữ ký. */

typedef struct {
    const char *data;
    size_t len;
    size_t pos;
} json_cursor_t;

static bool json_expect(json_cursor_t *cursor, char expected)
{
    if (cursor->pos >= cursor->len || cursor->data[cursor->pos] != expected) {
        return false;
    }
    cursor->pos++;
    return true;
}

static bool json_expect_literal(json_cursor_t *cursor, const char *literal)
{
    size_t literal_len = strlen(literal);
    if (cursor->len - cursor->pos < literal_len) {
        return false;
    }
    if (memcmp(cursor->data + cursor->pos, literal, literal_len) != 0) {
        return false;
    }
    cursor->pos += literal_len;
    return true;
}

static bool json_expect_key(json_cursor_t *cursor, const char *key)
{
    return json_expect(cursor, '"')
            && json_expect_literal(cursor, key)
            && json_expect(cursor, '"')
            && json_expect(cursor, ':');
}

static bool json_read_string(json_cursor_t *cursor, char *out, size_t out_size)
{
    if (!json_expect(cursor, '"')) {
        return false;
    }
    size_t written = 0;
    while (cursor->pos < cursor->len) {
        char character = cursor->data[cursor->pos];
        if (character == '"') {
            cursor->pos++;
            out[written] = '\0';
            return true;
        }
        /* Mọi field được ký đều là identifier, UUID, hex hoặc base64url. Không
         * cái nào hợp lệ mà chứa escape hay control char, nên từ chối cả hai
         * giữ scanner nhỏ và không có đường dẫn giải escape để tấn công. */
        if (character == '\\' || (unsigned char)character < 0x20
                || (unsigned char)character > 0x7E) {
            return false;
        }
        if (written + 1 >= out_size) {
            return false;
        }
        out[written++] = character;
        cursor->pos++;
    }
    return false;
}

static bool json_read_uint(json_cursor_t *cursor, uint64_t *out, uint64_t maximum)
{
    size_t start = cursor->pos;
    uint64_t value = 0;
    while (cursor->pos < cursor->len) {
        char character = cursor->data[cursor->pos];
        if (character < '0' || character > '9') {
            break;
        }
        if (value > maximum / 10u) {
            return false;
        }
        value = value * 10u + (uint64_t)(character - '0');
        if (value > maximum) {
            return false;
        }
        cursor->pos++;
    }
    if (cursor->pos == start) {
        return false;
    }
    /* JSON canonical không sinh số 0 đứng đầu. Từ chối để hai cách viết cùng
     * một số không thể cùng verify được. */
    if (cursor->data[start] == '0' && cursor->pos - start > 1) {
        return false;
    }
    *out = value;
    return true;
}

/* ---------- payload ---------- */

typedef struct {
    char aggregation[FACE_ASSERTION_IDENTIFIER_MAX + 1];
    char assertion_id[FACE_ASSERTION_UUID_LEN + 1];
    char audience_controller_id[FACE_ASSERTION_IDENTIFIER_MAX + 1];
    char calibration_id[FACE_ASSERTION_UUID_LEN + 1];
    char camera_id[FACE_ASSERTION_IDENTIFIER_MAX + 1];
    char challenge_id[FACE_ASSERTION_CHALLENGE_MAX + 1];
    uint64_t expires_at_epoch;
    char factor[FACE_ASSERTION_IDENTIFIER_MAX + 1];
    uint64_t issued_at_epoch;
    char issuer_id[FACE_ASSERTION_IDENTIFIER_MAX + 1];
    char key_id[FACE_ASSERTION_IDENTIFIER_MAX + 1];
    char model_name[FACE_ASSERTION_IDENTIFIER_MAX + 1];
    char model_sha256[FACE_ASSERTION_SHA256_HEX_LEN + 1];
    char model_version[FACE_ASSERTION_IDENTIFIER_MAX + 1];
    char pad_provider[FACE_ASSERTION_IDENTIFIER_MAX + 1];
    char pad_result[FACE_ASSERTION_IDENTIFIER_MAX + 1];
    char pad_version[FACE_ASSERTION_IDENTIFIER_MAX + 1];
    char result[FACE_ASSERTION_IDENTIFIER_MAX + 1];
    uint64_t score_ppm;
    char subject_id[FACE_ASSERTION_IDENTIFIER_MAX + 1];
    uint64_t version;
} face_payload_t;

#define READ_STRING_FIELD(cursor, key, field)                                   \
    do {                                                                        \
        if (!json_expect_key((cursor), (key))                                   \
                || !json_read_string((cursor), (field), sizeof(field))) {       \
            return false;                                                       \
        }                                                                       \
    } while (0)

#define READ_UINT_FIELD(cursor, key, field, maximum)                            \
    do {                                                                        \
        if (!json_expect_key((cursor), (key))                                   \
                || !json_read_uint((cursor), &(field), (maximum))) {            \
            return false;                                                       \
        }                                                                       \
    } while (0)

#define EXPECT_COMMA(cursor)                                                    \
    do {                                                                        \
        if (!json_expect((cursor), ',')) {                                      \
            return false;                                                       \
        }                                                                       \
    } while (0)

static bool parse_payload(const uint8_t *payload, size_t payload_len, face_payload_t *out)
{
    json_cursor_t cursor = { .data = (const char *)payload, .len = payload_len, .pos = 0 };
    memset(out, 0, sizeof *out);

    if (!json_expect(&cursor, '{')) {
        return false;
    }
    READ_STRING_FIELD(&cursor, "aggregation", out->aggregation);
    EXPECT_COMMA(&cursor);
    READ_STRING_FIELD(&cursor, "assertion_id", out->assertion_id);
    EXPECT_COMMA(&cursor);
    READ_STRING_FIELD(&cursor, "audience_controller_id", out->audience_controller_id);
    EXPECT_COMMA(&cursor);
    READ_STRING_FIELD(&cursor, "calibration_id", out->calibration_id);
    EXPECT_COMMA(&cursor);
    READ_STRING_FIELD(&cursor, "camera_id", out->camera_id);
    EXPECT_COMMA(&cursor);
    READ_STRING_FIELD(&cursor, "challenge_id", out->challenge_id);
    EXPECT_COMMA(&cursor);
    READ_UINT_FIELD(&cursor, "expires_at_epoch", out->expires_at_epoch, INT64_MAX);
    EXPECT_COMMA(&cursor);
    READ_STRING_FIELD(&cursor, "factor", out->factor);
    EXPECT_COMMA(&cursor);
    READ_UINT_FIELD(&cursor, "issued_at_epoch", out->issued_at_epoch, INT64_MAX);
    EXPECT_COMMA(&cursor);
    READ_STRING_FIELD(&cursor, "issuer_id", out->issuer_id);
    EXPECT_COMMA(&cursor);
    READ_STRING_FIELD(&cursor, "key_id", out->key_id);
    EXPECT_COMMA(&cursor);
    READ_STRING_FIELD(&cursor, "model_name", out->model_name);
    EXPECT_COMMA(&cursor);
    READ_STRING_FIELD(&cursor, "model_sha256", out->model_sha256);
    EXPECT_COMMA(&cursor);
    READ_STRING_FIELD(&cursor, "model_version", out->model_version);
    EXPECT_COMMA(&cursor);
    READ_STRING_FIELD(&cursor, "pad_provider", out->pad_provider);
    EXPECT_COMMA(&cursor);
    READ_STRING_FIELD(&cursor, "pad_result", out->pad_result);
    EXPECT_COMMA(&cursor);
    READ_STRING_FIELD(&cursor, "pad_version", out->pad_version);
    EXPECT_COMMA(&cursor);
    READ_STRING_FIELD(&cursor, "result", out->result);
    EXPECT_COMMA(&cursor);
    READ_UINT_FIELD(&cursor, "score_ppm", out->score_ppm, 1000000u);
    EXPECT_COMMA(&cursor);
    READ_STRING_FIELD(&cursor, "subject_id", out->subject_id);
    EXPECT_COMMA(&cursor);
    READ_UINT_FIELD(&cursor, "version", out->version, 1000000u);
    if (!json_expect(&cursor, '}')) {
        return false;
    }
    /* Không cho phép byte thừa sau dấu '}'. */
    return cursor.pos == cursor.len;
}

static bool payload_fields_are_well_formed(const face_payload_t *payload,
                                           const face_verify_params_t *params)
{
    if (payload->version != 1u) {
        return false;
    }
    if (!is_canonical_uuid(payload->assertion_id)
            || !is_canonical_uuid(payload->calibration_id)) {
        return false;
    }
    if (!is_lowercase_hex(payload->model_sha256, FACE_ASSERTION_SHA256_HEX_LEN)) {
        return false;
    }
    if (!is_challenge_id(payload->challenge_id)) {
        return false;
    }
    const char *identifiers[] = {
        payload->aggregation, payload->audience_controller_id, payload->camera_id,
        payload->factor, payload->issuer_id, payload->key_id, payload->model_name,
        payload->model_version, payload->pad_provider, payload->pad_result,
        payload->pad_version, payload->result, payload->subject_id,
    };
    for (size_t i = 0; i < sizeof identifiers / sizeof identifiers[0]; i++) {
        if (!is_identifier(identifiers[i])) {
            return false;
        }
    }
    if (payload->issued_at_epoch == 0u) {
        return false;
    }
    if (payload->expires_at_epoch <= payload->issued_at_epoch) {
        return false;
    }
    if (payload->expires_at_epoch - payload->issued_at_epoch
            > (uint64_t)params->maximum_ttl_seconds) {
        return false;
    }
    return true;
}

/* ---------- public API ---------- */

const char *face_verify_result_name(face_verify_result_t result)
{
    switch (result) {
    case FACE_VERIFY_OK:              return "ok";
    case FACE_VERIFY_ERR_SIZE:        return "size";
    case FACE_VERIFY_ERR_SEGMENTS:    return "segments";
    case FACE_VERIFY_ERR_PREFIX:      return "prefix";
    case FACE_VERIFY_ERR_BASE64:      return "base64";
    case FACE_VERIFY_ERR_SCHEMA:      return "schema";
    case FACE_VERIFY_ERR_UNKNOWN_KEY: return "unknown_key";
    case FACE_VERIFY_ERR_SIGNATURE:   return "signature";
    case FACE_VERIFY_ERR_ISSUER:      return "issuer";
    case FACE_VERIFY_ERR_AUDIENCE:    return "audience";
    case FACE_VERIFY_ERR_CHALLENGE:   return "challenge";
    case FACE_VERIFY_ERR_EXPIRED:     return "expired";
    case FACE_VERIFY_ERR_SKEW:        return "skew";
    case FACE_VERIFY_ERR_MODEL:       return "model";
    case FACE_VERIFY_ERR_CALIBRATION: return "calibration";
    case FACE_VERIFY_ERR_CLAIMS:      return "claims";
    case FACE_VERIFY_ERR_PAD:         return "pad";
    }
    return "unknown";
}

face_verify_result_t face_assertion_verify(const char *token, size_t token_len,
                                           const face_verify_params_t *params,
                                           face_verify_claims_t *out_claims)
{
    /* step 1: kích thước và số segment */
    if (token == NULL || params == NULL || out_claims == NULL) {
        return FACE_VERIFY_ERR_SIZE;
    }
    if (token_len == 0 || token_len > FACE_ASSERTION_MAX_TOKEN_BYTES) {
        return FACE_VERIFY_ERR_SIZE;
    }
    /* Transport gửi byte, không phải chuỗi C. Một NUL nhúng giữa token sẽ làm
     * strlen và memchr bất đồng, nên từ chối thẳng. */
    if (memchr(token, '\0', token_len) != NULL) {
        return FACE_VERIFY_ERR_SIZE;
    }

    const char *first_dot = (const char *)memchr(token, '.', token_len);
    if (first_dot == NULL) {
        return FACE_VERIFY_ERR_SEGMENTS;
    }
    size_t after_first = token_len - (size_t)(first_dot + 1 - token);
    const char *second_dot = (const char *)memchr(first_dot + 1, '.', after_first);
    if (second_dot == NULL) {
        return FACE_VERIFY_ERR_SEGMENTS;
    }
    size_t after_second = token_len - (size_t)(second_dot + 1 - token);
    if (memchr(second_dot + 1, '.', after_second) != NULL) {
        return FACE_VERIFY_ERR_SEGMENTS;
    }
    size_t prefix_len = (size_t)(first_dot - token);
    size_t payload_seg_len = (size_t)(second_dot - first_dot - 1);
    size_t signature_seg_len = after_second;
    if (payload_seg_len == 0 || signature_seg_len == 0) {
        return FACE_VERIFY_ERR_SEGMENTS;
    }

    /* step 2: prefix, không downgrade */
    if (prefix_len != strlen(FACE_ASSERTION_PREFIX)
            || memcmp(token, FACE_ASSERTION_PREFIX, prefix_len) != 0) {
        return FACE_VERIFY_ERR_PREFIX;
    }

    /* step 3: base64url canonical, giới hạn payload trước khi parse */
    uint8_t payload_bytes[FACE_ASSERTION_MAX_PAYLOAD_BYTES];
    size_t payload_len = 0;
    if (!b64url_decode(first_dot + 1, payload_seg_len,
            payload_bytes, sizeof payload_bytes, &payload_len)) {
        return FACE_VERIFY_ERR_BASE64;
    }
    uint8_t signature[FACE_ASSERTION_SIGNATURE_BYTES];
    size_t signature_len = 0;
    if (!b64url_decode(second_dot + 1, signature_seg_len,
            signature, sizeof signature, &signature_len)
            || signature_len != sizeof signature) {
        return FACE_VERIFY_ERR_BASE64;
    }

    /* step 4: closed-world schema, type và range */
    face_payload_t payload;
    if (!parse_payload(payload_bytes, payload_len, &payload)) {
        return FACE_VERIFY_ERR_SCHEMA;
    }
    if (!payload_fields_are_well_formed(&payload, params)) {
        return FACE_VERIFY_ERR_SCHEMA;
    }

    memset(out_claims, 0, sizeof *out_claims);
    memcpy(out_claims->assertion_id, payload.assertion_id, sizeof out_claims->assertion_id);
    memcpy(out_claims->subject_id, payload.subject_id, sizeof out_claims->subject_id);
    memcpy(out_claims->camera_id, payload.camera_id, sizeof out_claims->camera_id);
    out_claims->score_ppm = (uint32_t)payload.score_ppm;
    out_claims->issued_at_epoch = (int64_t)payload.issued_at_epoch;
    out_claims->expires_at_epoch = (int64_t)payload.expires_at_epoch;
    out_claims->pad_ran = true;
    return FACE_VERIFY_OK;
}
```

Ghi chú: `ct_string_equal` và `signature` chưa được dùng ở stage này. Để tránh `-Werror=unused-function`, tạm thêm ngay dưới `ct_string_equal`:

```c
/* Dùng từ Task 4 trở đi (step 6-7). */
static bool ct_string_equal(const char *left, const char *right) __attribute__((unused));
```

Không cần cho `signature`: biến đó đã được đọc trong điều kiện `signature_len != sizeof signature`.

- [ ] **Step 6: Chạy test để xác nhận nó pass**

```bash
cd /home/huynn/smart_home/node_rfid_finger_print
rm -rf /tmp/access-node-tests
cmake -S test -B /tmp/access-node-tests
cmake --build /tmp/access-node-tests
ctest --test-dir /tmp/access-node-tests --output-on-failure -R face_assertion_tests
```

Expected: `face_assertion tests passed` và `1 tests passed, 0 tests failed out of 1`

- [ ] **Step 7: Commit**

```bash
cd /home/huynn/smart_home
git add node_rfid_finger_print/include/face_assertion_verify.h \
        node_rfid_finger_print/src/face_assertion_verify.c \
        node_rfid_finger_print/test/test_face_assertion.c \
        node_rfid_finger_print/test/CMakeLists.txt
git commit -m "feat: add Face Assertion structure, base64url and closed-world schema checks"
```

---

## Task 4: Verifier phần 2 — key allowlist, HMAC-SHA256, issuer và audience

Steps 5-7. Đây là nơi crypto seam của `access_credential_privacy.c` được nhân bản: PSA trên ESP, OpenSSL trên host.

**Files:**
- Modify: `node_rfid_finger_print/src/face_assertion_verify.c`
- Modify: `node_rfid_finger_print/test/test_face_assertion.c`
- Test: `node_rfid_finger_print/test/test_face_assertion.c`

**Interfaces:**
- Consumes: `face_assertion_verify()` sau Task 3; `face_verify_params_t.key`, `.key_len`, `.expected_key_id`, `.expected_issuer_id`, `.expected_audience_controller_id`.
- Produces: các nhánh trả `FACE_VERIFY_ERR_UNKNOWN_KEY`, `FACE_VERIFY_ERR_SIGNATURE`, `FACE_VERIFY_ERR_ISSUER`, `FACE_VERIFY_ERR_AUDIENCE`.

- [ ] **Step 1: Viết test thất bại**

Thêm vào `node_rfid_finger_print/test/test_face_assertion.c`, ngay trước `test_result_names_are_never_null`:

```c
/* ---- steps 5-7 ---- */

static void test_short_or_missing_key_is_refused(void)
{
    face_verify_params_t params;
    face_verify_claims_t claims;
    default_params(&params);
    params.key_len = 31;
    assert(face_assertion_verify(FACE_VECTOR_TOKEN, strlen(FACE_VECTOR_TOKEN),
            &params, &claims) == FACE_VERIFY_ERR_UNKNOWN_KEY);

    default_params(&params);
    params.key = NULL;
    assert(face_assertion_verify(FACE_VECTOR_TOKEN, strlen(FACE_VECTOR_TOKEN),
            &params, &claims) == FACE_VERIFY_ERR_UNKNOWN_KEY);
}

static void test_unknown_key_id_is_refused(void)
{
    face_verify_params_t params;
    face_verify_claims_t claims;
    default_params(&params);
    params.expected_key_id = "some-other-key";
    assert(face_assertion_verify(FACE_VECTOR_TOKEN, strlen(FACE_VECTOR_TOKEN),
            &params, &claims) == FACE_VERIFY_ERR_UNKNOWN_KEY);
}

static void test_tampered_signature_is_refused(void)
{
    char token[8192];
    snprintf(token, sizeof token, "%s", FACE_VECTOR_TOKEN);
    size_t length = strlen(token);
    /* Lật một ký tự trong signature segment. */
    token[length - 1] = (token[length - 1] == 'A') ? 'B' : 'A';
    assert(verify_token(token) == FACE_VERIFY_ERR_SIGNATURE);
}

static void test_tampered_payload_is_refused(void)
{
    /* Đổi subject_id nhưng giữ chữ ký cũ: cấu trúc vẫn hợp lệ, chữ ký thì không. */
    char payload[2048];
    char token[8192];
    default_payload(payload, sizeof payload);
    sign_payload(payload, token, sizeof token);

    char *needle = strstr(token, "cGVyc29uLTEyMw");   /* base64 của "person-123" */
    (void)needle;
    char tampered[2048];
    format_payload(tampered, sizeof tampered, DEFAULT_AGGREGATION, DEFAULT_FACTOR,
            DEFAULT_RESULT, DEFAULT_PAD_RESULT, FACE_VECTOR_ISSUED_AT,
            FACE_VECTOR_EXPIRES_AT, FACE_VECTOR_SCORE_PPM + 1);

    char tampered_segment[4096];
    b64url_encode((const uint8_t *)tampered, strlen(tampered),
            tampered_segment, sizeof tampered_segment);

    /* Ghép payload mới với signature cũ. */
    const char *original_signature = strrchr(token, '.');
    assert(original_signature != NULL);
    char spliced[8192];
    snprintf(spliced, sizeof spliced, "fa1.%s%s", tampered_segment, original_signature);
    assert(verify_token(spliced) == FACE_VERIFY_ERR_SIGNATURE);
}

static void test_wrong_secret_is_refused(void)
{
    face_verify_params_t params;
    face_verify_claims_t claims;
    static const uint8_t other_key[32] = { 0x5a };
    default_params(&params);
    params.key = other_key;
    params.key_len = sizeof other_key;
    assert(face_assertion_verify(FACE_VECTOR_TOKEN, strlen(FACE_VECTOR_TOKEN),
            &params, &claims) == FACE_VERIFY_ERR_SIGNATURE);
}

static void test_wrong_issuer_and_audience_are_refused(void)
{
    face_verify_params_t params;
    face_verify_claims_t claims;

    default_params(&params);
    params.expected_issuer_id = "face-node-somewhere-else";
    assert(face_assertion_verify(FACE_VECTOR_TOKEN, strlen(FACE_VECTOR_TOKEN),
            &params, &claims) == FACE_VERIFY_ERR_ISSUER);

    default_params(&params);
    params.expected_audience_controller_id = "door-controller-2";
    assert(face_assertion_verify(FACE_VECTOR_TOKEN, strlen(FACE_VECTOR_TOKEN),
            &params, &claims) == FACE_VERIFY_ERR_AUDIENCE);
}
```

Thêm vào `main()` trước `test_result_names_are_never_null();`:

```c
    test_short_or_missing_key_is_refused();
    test_unknown_key_id_is_refused();
    test_tampered_signature_is_refused();
    test_tampered_payload_is_refused();
    test_wrong_secret_is_refused();
    test_wrong_issuer_and_audience_are_refused();
```

- [ ] **Step 2: Chạy test để xác nhận nó fail**

```bash
cd /home/huynn/smart_home/node_rfid_finger_print
cmake --build /tmp/access-node-tests
ctest --test-dir /tmp/access-node-tests --output-on-failure -R face_assertion_tests
```

Expected: FAIL — assertion failure trong `test_short_or_missing_key_is_refused` (verifier hiện trả `FACE_VERIFY_OK`)

- [ ] **Step 3: Thêm crypto seam vào implementation**

Trong `node_rfid_finger_print/src/face_assertion_verify.c`, thêm ngay sau `#include <string.h>`:

```c
#ifdef ESP_PLATFORM
#include "psa/crypto.h"
#else
#include <openssl/evp.h>
#include <openssl/hmac.h>
#endif
```

Và bỏ `__attribute__((unused))` khỏi khai báo `ct_string_equal`. Thêm hàm HMAC ngay sau khối base64url:

```c
/* ---------- HMAC-SHA256 ----------
 * Cùng seam như access_credential_privacy.c: PSA trên ESP-IDF, OpenSSL trên
 * host để ctest chạy được đúng thuật toán. */

static bool hmac_sha256(const uint8_t *key, size_t key_len,
                        const uint8_t *message, size_t message_len,
                        uint8_t out[FACE_ASSERTION_SIGNATURE_BYTES])
{
#ifdef ESP_PLATFORM
    if (psa_crypto_init() != PSA_SUCCESS) {
        return false;
    }
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&attributes, PSA_ALG_HMAC(PSA_ALG_SHA_256));
    psa_set_key_type(&attributes, PSA_KEY_TYPE_HMAC);
    psa_set_key_bits(&attributes, key_len * 8u);

    psa_key_id_t key_handle = 0;
    if (psa_import_key(&attributes, key, key_len, &key_handle) != PSA_SUCCESS) {
        return false;
    }
    size_t mac_len = 0;
    psa_status_t status = psa_mac_compute(key_handle, PSA_ALG_HMAC(PSA_ALG_SHA_256),
            message, message_len, out, FACE_ASSERTION_SIGNATURE_BYTES, &mac_len);
    psa_destroy_key(key_handle);
    return status == PSA_SUCCESS && mac_len == FACE_ASSERTION_SIGNATURE_BYTES;
#else
    unsigned int mac_len = 0;
    const unsigned char *mac = HMAC(EVP_sha256(), key, (int)key_len,
            message, message_len, out, &mac_len);
    return mac != NULL && mac_len == FACE_ASSERTION_SIGNATURE_BYTES;
#endif
}
```

- [ ] **Step 4: Chèn steps 5-7 vào `face_assertion_verify`**

Trong `face_assertion_verify`, thay khối kết thúc (từ `memset(out_claims, ...)` tới `return FACE_VERIFY_OK;`) bằng:

```c
    /* step 5: lấy key theo key_id từ allowlist */
    if (params->key == NULL || params->key_len < FACE_ASSERTION_MIN_KEY_BYTES) {
        return FACE_VERIFY_ERR_UNKNOWN_KEY;
    }
    if (!ct_string_equal(payload.key_id, params->expected_key_id)) {
        return FACE_VERIFY_ERR_UNKNOWN_KEY;
    }

    /* step 6: HMAC trên đúng signing input, so sánh constant-time.
     * Signing input là byte gốc "fa1." + payload segment — không parse rồi
     * serialize lại. */
    uint8_t expected_signature[FACE_ASSERTION_SIGNATURE_BYTES];
    size_t signing_input_len = (size_t)(second_dot - token);
    if (!hmac_sha256(params->key, params->key_len,
            (const uint8_t *)token, signing_input_len, expected_signature)) {
        return FACE_VERIFY_ERR_SIGNATURE;
    }
    if (ct_memcmp(expected_signature, signature, sizeof expected_signature) != 0) {
        return FACE_VERIFY_ERR_SIGNATURE;
    }

    /* step 7: issuer và audience đã provision */
    if (!ct_string_equal(payload.issuer_id, params->expected_issuer_id)) {
        return FACE_VERIFY_ERR_ISSUER;
    }
    if (!ct_string_equal(payload.audience_controller_id,
            params->expected_audience_controller_id)) {
        return FACE_VERIFY_ERR_AUDIENCE;
    }

    memset(out_claims, 0, sizeof *out_claims);
    memcpy(out_claims->assertion_id, payload.assertion_id, sizeof out_claims->assertion_id);
    memcpy(out_claims->subject_id, payload.subject_id, sizeof out_claims->subject_id);
    memcpy(out_claims->camera_id, payload.camera_id, sizeof out_claims->camera_id);
    out_claims->score_ppm = (uint32_t)payload.score_ppm;
    out_claims->issued_at_epoch = (int64_t)payload.issued_at_epoch;
    out_claims->expires_at_epoch = (int64_t)payload.expires_at_epoch;
    out_claims->pad_ran = true;
    return FACE_VERIFY_OK;
```

- [ ] **Step 5: Chạy test để xác nhận nó pass**

```bash
cd /home/huynn/smart_home/node_rfid_finger_print
cmake --build /tmp/access-node-tests
ctest --test-dir /tmp/access-node-tests --output-on-failure -R face_assertion_tests
```

Expected: `face_assertion tests passed`

- [ ] **Step 6: Commit**

```bash
cd /home/huynn/smart_home
git add node_rfid_finger_print/src/face_assertion_verify.c \
        node_rfid_finger_print/test/test_face_assertion.c
git commit -m "feat: verify Face Assertion HMAC signature, key id, issuer and audience"
```

---

## Task 5: Verifier phần 3 — challenge, thời gian, model/calibration, claims và PAD

Steps 8-11, cộng test thứ tự chứng minh chữ ký được kiểm trước hết hạn.

**Files:**
- Modify: `node_rfid_finger_print/src/face_assertion_verify.c`
- Modify: `node_rfid_finger_print/test/test_face_assertion.c`
- Test: `node_rfid_finger_print/test/test_face_assertion.c`

**Interfaces:**
- Consumes: `face_assertion_verify()` sau Task 4.
- Produces: nhánh `FACE_VERIFY_ERR_CHALLENGE`, `FACE_VERIFY_ERR_EXPIRED`, `FACE_VERIFY_ERR_SKEW`, `FACE_VERIFY_ERR_MODEL`, `FACE_VERIFY_ERR_CALIBRATION`, `FACE_VERIFY_ERR_CLAIMS`, `FACE_VERIFY_ERR_PAD`; trường `face_verify_claims_t.pad_ran`.

- [ ] **Step 1: Viết test thất bại**

Thêm vào `node_rfid_finger_print/test/test_face_assertion.c`, trước `test_result_names_are_never_null`:

```c
/* ---- steps 8-11 ---- */

static void test_wrong_challenge_is_refused(void)
{
    face_verify_params_t params;
    face_verify_claims_t claims;
    default_params(&params);
    params.active_challenge_id = "BQYHCAkKCwwNDg8QERITFA";
    assert(face_assertion_verify(FACE_VECTOR_TOKEN, strlen(FACE_VECTOR_TOKEN),
            &params, &claims) == FACE_VERIFY_ERR_CHALLENGE);

    /* Không có challenge active nghĩa là không có transaction nào để bind vào. */
    default_params(&params);
    params.active_challenge_id = NULL;
    assert(face_assertion_verify(FACE_VECTOR_TOKEN, strlen(FACE_VECTOR_TOKEN),
            &params, &claims) == FACE_VERIFY_ERR_CHALLENGE);
}

static void test_expiry_and_skew(void)
{
    face_verify_params_t params;
    face_verify_claims_t claims;

    /* Đúng thời điểm hết hạn vẫn còn hợp lệ; sau đó thì không. */
    default_params(&params);
    params.now_epoch_s = FACE_VECTOR_EXPIRES_AT;
    assert(face_assertion_verify(FACE_VECTOR_TOKEN, strlen(FACE_VECTOR_TOKEN),
            &params, &claims) == FACE_VERIFY_OK);

    default_params(&params);
    params.now_epoch_s = FACE_VECTOR_EXPIRES_AT + 1;
    assert(face_assertion_verify(FACE_VECTOR_TOKEN, strlen(FACE_VECTOR_TOKEN),
            &params, &claims) == FACE_VERIFY_ERR_EXPIRED);

    /* Ký trong tương lai quá skew cho phép. */
    default_params(&params);
    params.now_epoch_s = FACE_VECTOR_ISSUED_AT - 3;
    assert(face_assertion_verify(FACE_VECTOR_TOKEN, strlen(FACE_VECTOR_TOKEN),
            &params, &claims) == FACE_VERIFY_ERR_SKEW);

    /* Đúng ranh giới skew vẫn chấp nhận. */
    default_params(&params);
    params.now_epoch_s = FACE_VECTOR_ISSUED_AT - 2;
    assert(face_assertion_verify(FACE_VECTOR_TOKEN, strlen(FACE_VECTOR_TOKEN),
            &params, &claims) == FACE_VERIFY_OK);
}

static void test_model_and_calibration_allowlist(void)
{
    face_verify_params_t params;
    face_verify_claims_t claims;

    default_params(&params);
    params.expected_model_sha256 =
            "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
    assert(face_assertion_verify(FACE_VECTOR_TOKEN, strlen(FACE_VECTOR_TOKEN),
            &params, &claims) == FACE_VERIFY_ERR_MODEL);

    default_params(&params);
    params.expected_calibration_id = "00000000-0000-4000-8000-000000000000";
    assert(face_assertion_verify(FACE_VECTOR_TOKEN, strlen(FACE_VECTOR_TOKEN),
            &params, &claims) == FACE_VERIFY_ERR_CALIBRATION);
}

static void test_claims_must_be_accepted_face_with_right_aggregation(void)
{
    char payload[2048];

    format_payload(payload, sizeof payload, DEFAULT_AGGREGATION, "iris",
            DEFAULT_RESULT, DEFAULT_PAD_RESULT, FACE_VECTOR_ISSUED_AT,
            FACE_VECTOR_EXPIRES_AT, FACE_VECTOR_SCORE_PPM);
    assert(verify_payload(payload) == FACE_VERIFY_ERR_CLAIMS);

    format_payload(payload, sizeof payload, DEFAULT_AGGREGATION, DEFAULT_FACTOR,
            "rejected", DEFAULT_PAD_RESULT, FACE_VECTOR_ISSUED_AT,
            FACE_VECTOR_EXPIRES_AT, FACE_VECTOR_SCORE_PPM);
    assert(verify_payload(payload) == FACE_VERIFY_ERR_CLAIMS);

    format_payload(payload, sizeof payload, "mean_template_per_identity", DEFAULT_FACTOR,
            DEFAULT_RESULT, DEFAULT_PAD_RESULT, FACE_VECTOR_ISSUED_AT,
            FACE_VECTOR_EXPIRES_AT, FACE_VECTOR_SCORE_PPM);
    assert(verify_payload(payload) == FACE_VERIFY_ERR_CLAIMS);
}

static void test_pad_gate_works_in_both_directions(void)
{
    char payload[2048];
    char token[8192];
    face_verify_params_t params;
    face_verify_claims_t claims;

    format_payload(payload, sizeof payload, DEFAULT_AGGREGATION, DEFAULT_FACTOR,
            DEFAULT_RESULT, "not_run", FACE_VECTOR_ISSUED_AT,
            FACE_VECTOR_EXPIRES_AT, FACE_VECTOR_SCORE_PPM);
    sign_payload(payload, token, sizeof token);

    /* Mặc định production: "not_run" bị từ chối. */
    default_params(&params);
    assert(face_assertion_verify(token, strlen(token), &params, &claims)
            == FACE_VERIFY_ERR_PAD);

    /* Prototype profile: "not_run" được chấp nhận, và claims ghi lại sự thật. */
    default_params(&params);
    params.allow_prototype_pad = true;
    assert(face_assertion_verify(token, strlen(token), &params, &claims)
            == FACE_VERIFY_OK);
    assert(!claims.pad_ran);

    /* "failed" bị từ chối ở cả hai chế độ — prototype không phải cửa hậu. */
    format_payload(payload, sizeof payload, DEFAULT_AGGREGATION, DEFAULT_FACTOR,
            DEFAULT_RESULT, "failed", FACE_VECTOR_ISSUED_AT,
            FACE_VECTOR_EXPIRES_AT, FACE_VECTOR_SCORE_PPM);
    sign_payload(payload, token, sizeof token);

    default_params(&params);
    assert(face_assertion_verify(token, strlen(token), &params, &claims)
            == FACE_VERIFY_ERR_PAD);
    default_params(&params);
    params.allow_prototype_pad = true;
    assert(face_assertion_verify(token, strlen(token), &params, &claims)
            == FACE_VERIFY_ERR_PAD);
}

static void test_signature_is_checked_before_expiry(void)
{
    /* Một token vừa sai chữ ký vừa hết hạn phải trả ERR_SIGNATURE. Nếu nó trả
     * ERR_EXPIRED thì thứ tự fail-closed đã bị đảo, và attacker học được thông
     * tin về nội dung payload trước khi chứng minh được quyền ký. */
    face_verify_params_t params;
    face_verify_claims_t claims;
    char token[8192];
    snprintf(token, sizeof token, "%s", FACE_VECTOR_TOKEN);
    size_t length = strlen(token);
    token[length - 1] = (token[length - 1] == 'A') ? 'B' : 'A';

    default_params(&params);
    params.now_epoch_s = FACE_VECTOR_EXPIRES_AT + 3600;
    assert(face_assertion_verify(token, strlen(token), &params, &claims)
            == FACE_VERIFY_ERR_SIGNATURE);
}
```

Thêm vào `main()` trước `test_result_names_are_never_null();`:

```c
    test_wrong_challenge_is_refused();
    test_expiry_and_skew();
    test_model_and_calibration_allowlist();
    test_claims_must_be_accepted_face_with_right_aggregation();
    test_pad_gate_works_in_both_directions();
    test_signature_is_checked_before_expiry();
```

- [ ] **Step 2: Chạy test để xác nhận nó fail**

```bash
cd /home/huynn/smart_home/node_rfid_finger_print
cmake --build /tmp/access-node-tests
ctest --test-dir /tmp/access-node-tests --output-on-failure -R face_assertion_tests
```

Expected: FAIL trong `test_wrong_challenge_is_refused`

- [ ] **Step 3: Chèn steps 8-11 vào implementation**

Trong `node_rfid_finger_print/src/face_assertion_verify.c`, chèn ngay sau khối step 7 (trước `memset(out_claims, ...)`):

```c
    /* step 8: challenge còn active, so sánh constant-time */
    if (params->active_challenge_id == NULL
            || !ct_string_equal(payload.challenge_id, params->active_challenge_id)) {
        return FACE_VERIFY_ERR_CHALLENGE;
    }

    /* step 9: issued-at, expiry, TTL và clock skew.
     * TTL tối đa đã kiểm ở step 4 vì nó chỉ phụ thuộc payload. Ở đây so với
     * đồng hồ mà caller cấp. */
    int64_t issued_at = (int64_t)payload.issued_at_epoch;
    int64_t expires_at = (int64_t)payload.expires_at_epoch;
    if (params->now_epoch_s > expires_at) {
        return FACE_VERIFY_ERR_EXPIRED;
    }
    if (issued_at - params->now_epoch_s > (int64_t)params->maximum_clock_skew_seconds) {
        return FACE_VERIFY_ERR_SKEW;
    }

    /* step 10: model và calibration nằm trong allowlist đã deploy */
    if (!ct_string_equal(payload.model_sha256, params->expected_model_sha256)) {
        return FACE_VERIFY_ERR_MODEL;
    }
    if (!ct_string_equal(payload.calibration_id, params->expected_calibration_id)) {
        return FACE_VERIFY_ERR_CALIBRATION;
    }

    /* step 11: factor, result, aggregation, và cổng PAD */
    if (strcmp(payload.factor, "face") != 0
            || strcmp(payload.result, "accepted") != 0
            || strcmp(payload.aggregation, "max_template_per_identity") != 0) {
        return FACE_VERIFY_ERR_CLAIMS;
    }
    bool pad_ran;
    if (strcmp(payload.pad_result, "passed") == 0) {
        pad_ran = true;
    } else if (params->allow_prototype_pad && strcmp(payload.pad_result, "not_run") == 0) {
        /* Prototype profile chấp nhận đúng một giá trị thêm. "failed" không bao
         * giờ được chấp nhận: prototype là thiếu PAD, không phải bỏ qua PAD. */
        pad_ran = false;
    } else {
        return FACE_VERIFY_ERR_PAD;
    }
```

Rồi sửa dòng gán `pad_ran` ở cuối:

```c
    out_claims->pad_ran = pad_ran;
```

- [ ] **Step 4: Chạy test để xác nhận nó pass**

```bash
cd /home/huynn/smart_home/node_rfid_finger_print
cmake --build /tmp/access-node-tests
ctest --test-dir /tmp/access-node-tests --output-on-failure -R face_assertion_tests
```

Expected: `face_assertion tests passed`

- [ ] **Step 5: Chạy toàn bộ suite**

```bash
cd /home/huynn/smart_home/node_rfid_finger_print
ctest --test-dir /tmp/access-node-tests --output-on-failure
```

Expected: mọi target pass

- [ ] **Step 6: Commit**

```bash
cd /home/huynn/smart_home
git add node_rfid_finger_print/src/face_assertion_verify.c \
        node_rfid_finger_print/test/test_face_assertion.c
git commit -m "feat: complete Face Assertion verification with challenge, time, model and PAD gates"
```

---

## Task 6: Replay cache có giới hạn, không bao giờ evict entry còn sống

Step 12-13 của protocol. Cache RAM-only, dung lượng cố định, không heap. Quy tắc từ `FACE_ASSERTION_PROTOCOL.md`: "Nếu cache đầy khi các entry vẫn active, từ chối assertion mới; không evict entry active."

**Files:**
- Create: `node_rfid_finger_print/include/face_replay_cache.h`
- Create: `node_rfid_finger_print/src/face_replay_cache.c`
- Create: `node_rfid_finger_print/test/test_face_unlock.c`
- Modify: `node_rfid_finger_print/test/CMakeLists.txt`
- Test: `node_rfid_finger_print/test/test_face_unlock.c`

**Interfaces:**
- Consumes: `FACE_ASSERTION_UUID_LEN` từ `face_assertion_verify.h`.
- Produces:
  - `face_replay_status_t { FACE_REPLAY_ACCEPTED, FACE_REPLAY_DUPLICATE, FACE_REPLAY_FULL }`
  - `face_replay_cache_t`, `FACE_REPLAY_CACHE_CAPACITY` = 8
  - `void face_replay_cache_reset(face_replay_cache_t *cache);`
  - `face_replay_status_t face_replay_cache_admit(face_replay_cache_t *cache, const char *assertion_id, int64_t expires_at_epoch, int64_t now_epoch_s);`

- [ ] **Step 1: Viết test thất bại**

Tạo `node_rfid_finger_print/test/test_face_unlock.c`:

```c
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "face_replay_cache.h"

static const char *const IDS[] = {
    "00000000-0000-4000-8000-000000000001",
    "00000000-0000-4000-8000-000000000002",
    "00000000-0000-4000-8000-000000000003",
    "00000000-0000-4000-8000-000000000004",
    "00000000-0000-4000-8000-000000000005",
    "00000000-0000-4000-8000-000000000006",
    "00000000-0000-4000-8000-000000000007",
    "00000000-0000-4000-8000-000000000008",
    "00000000-0000-4000-8000-000000000009",
};

static void test_first_use_is_accepted(void)
{
    face_replay_cache_t cache;
    face_replay_cache_reset(&cache);
    assert(face_replay_cache_admit(&cache, IDS[0], 1005, 1000) == FACE_REPLAY_ACCEPTED);
}

static void test_second_use_of_same_id_is_duplicate(void)
{
    face_replay_cache_t cache;
    face_replay_cache_reset(&cache);
    assert(face_replay_cache_admit(&cache, IDS[0], 1005, 1000) == FACE_REPLAY_ACCEPTED);
    assert(face_replay_cache_admit(&cache, IDS[0], 1005, 1000) == FACE_REPLAY_DUPLICATE);
}

static void test_expired_entry_still_blocks_its_own_id(void)
{
    /* Một assertion đã dùng không được phép chạy lại chỉ vì nó đã hết hạn.
     * Kiểm tra hết hạn là việc của verifier, không phải của cache. */
    face_replay_cache_t cache;
    face_replay_cache_reset(&cache);
    assert(face_replay_cache_admit(&cache, IDS[0], 1005, 1000) == FACE_REPLAY_ACCEPTED);
    assert(face_replay_cache_admit(&cache, IDS[0], 1005, 99999) == FACE_REPLAY_DUPLICATE);
}

static void test_full_cache_of_active_entries_refuses_new_ids(void)
{
    face_replay_cache_t cache;
    face_replay_cache_reset(&cache);
    for (size_t i = 0; i < FACE_REPLAY_CACHE_CAPACITY; i++) {
        assert(face_replay_cache_admit(&cache, IDS[i], 1005, 1000) == FACE_REPLAY_ACCEPTED);
    }
    /* Tất cả 8 entry còn active. Entry thứ 9 bị từ chối chứ không đẩy ai ra:
     * evict một entry active nghĩa là mở lại cửa cho chính assertion đó. */
    assert(face_replay_cache_admit(&cache, IDS[FACE_REPLAY_CACHE_CAPACITY], 1005, 1000)
            == FACE_REPLAY_FULL);
}

static void test_expired_slot_is_reclaimed_for_a_different_id(void)
{
    face_replay_cache_t cache;
    face_replay_cache_reset(&cache);
    for (size_t i = 0; i < FACE_REPLAY_CACHE_CAPACITY; i++) {
        assert(face_replay_cache_admit(&cache, IDS[i], 1005, 1000) == FACE_REPLAY_ACCEPTED);
    }
    /* Sau khi mọi entry hết hạn, slot được tái sử dụng cho id khác. */
    assert(face_replay_cache_admit(&cache, IDS[FACE_REPLAY_CACHE_CAPACITY], 2005, 2000)
            == FACE_REPLAY_ACCEPTED);
}

static void test_reset_clears_history(void)
{
    face_replay_cache_t cache;
    face_replay_cache_reset(&cache);
    assert(face_replay_cache_admit(&cache, IDS[0], 1005, 1000) == FACE_REPLAY_ACCEPTED);
    face_replay_cache_reset(&cache);
    assert(face_replay_cache_admit(&cache, IDS[0], 1005, 1000) == FACE_REPLAY_ACCEPTED);
}

static void test_null_and_oversized_inputs_are_refused(void)
{
    face_replay_cache_t cache;
    face_replay_cache_reset(&cache);
    assert(face_replay_cache_admit(NULL, IDS[0], 1005, 1000) == FACE_REPLAY_FULL);
    assert(face_replay_cache_admit(&cache, NULL, 1005, 1000) == FACE_REPLAY_FULL);
    assert(face_replay_cache_admit(&cache, "", 1005, 1000) == FACE_REPLAY_FULL);
    assert(face_replay_cache_admit(&cache,
            "00000000-0000-4000-8000-000000000001-too-long", 1005, 1000) == FACE_REPLAY_FULL);
}

int main(void)
{
    test_first_use_is_accepted();
    test_second_use_of_same_id_is_duplicate();
    test_expired_entry_still_blocks_its_own_id();
    test_full_cache_of_active_entries_refuses_new_ids();
    test_expired_slot_is_reclaimed_for_a_different_id();
    test_reset_clears_history();
    test_null_and_oversized_inputs_are_refused();
    printf("face_unlock tests passed\n");
    return 0;
}
```

- [ ] **Step 2: Thêm target ctest**

Thêm vào cuối `node_rfid_finger_print/test/CMakeLists.txt`:

```cmake
add_executable(face_unlock_tests
    test_face_unlock.c
    ../src/face_replay_cache.c
)
target_include_directories(face_unlock_tests PRIVATE ../include)
target_compile_options(face_unlock_tests PRIVATE -Wall -Wextra -Werror)
add_test(NAME face_unlock_tests COMMAND face_unlock_tests)
```

- [ ] **Step 3: Chạy để xác nhận nó fail**

```bash
cd /home/huynn/smart_home/node_rfid_finger_print
rm -rf /tmp/access-node-tests
cmake -S test -B /tmp/access-node-tests
```

Expected: FAIL — `Cannot find source file: ../src/face_replay_cache.c`

- [ ] **Step 4: Viết header**

Tạo `node_rfid_finger_print/include/face_replay_cache.h`:

```c
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "face_assertion_verify.h"

/* 8 slot đủ chứa mọi assertion có thể còn sống cùng lúc: TTL tối đa 5 giây và
 * cooldown phía laptop là 10 giây, nên thực tế chỉ có một. Cache nằm hoàn toàn
 * trong RAM: reboot xoá lịch sử, nhưng challenge cũng mất theo, nên assertion
 * cũ vẫn không thể dùng lại. */
#define FACE_REPLAY_CACHE_CAPACITY 8

typedef enum {
    FACE_REPLAY_ACCEPTED = 0,
    FACE_REPLAY_DUPLICATE,
    FACE_REPLAY_FULL,
} face_replay_status_t;

typedef struct {
    char assertion_id[FACE_ASSERTION_UUID_LEN + 1];
    int64_t expires_at_epoch;
    bool used;
} face_replay_entry_t;

typedef struct {
    face_replay_entry_t entries[FACE_REPLAY_CACHE_CAPACITY];
} face_replay_cache_t;

void face_replay_cache_reset(face_replay_cache_t *cache);

/* Trả ACCEPTED và ghi nhận assertion_id, DUPLICATE nếu id đã từng dùng, hoặc
 * FULL nếu mọi slot đang giữ một assertion chưa hết hạn. Input không hợp lệ
 * cũng trả FULL: fail-closed, gọi sai không bao giờ mở được cửa. */
face_replay_status_t face_replay_cache_admit(face_replay_cache_t *cache,
                                             const char *assertion_id,
                                             int64_t expires_at_epoch,
                                             int64_t now_epoch_s);
```

- [ ] **Step 5: Viết implementation**

Tạo `node_rfid_finger_print/src/face_replay_cache.c`:

```c
#include "face_replay_cache.h"

#include <string.h>

void face_replay_cache_reset(face_replay_cache_t *cache)
{
    if (cache == NULL) {
        return;
    }
    memset(cache, 0, sizeof *cache);
}

face_replay_status_t face_replay_cache_admit(face_replay_cache_t *cache,
                                             const char *assertion_id,
                                             int64_t expires_at_epoch,
                                             int64_t now_epoch_s)
{
    if (cache == NULL || assertion_id == NULL) {
        return FACE_REPLAY_FULL;
    }
    size_t id_len = strnlen(assertion_id, FACE_ASSERTION_UUID_LEN + 1);
    if (id_len == 0 || id_len > FACE_ASSERTION_UUID_LEN) {
        return FACE_REPLAY_FULL;
    }

    /* Pass 1: id đã dùng thì luôn là duplicate, kể cả khi entry đã hết hạn.
     * Hết hạn chỉ cho phép tái sử dụng slot cho một id KHÁC. */
    for (size_t i = 0; i < FACE_REPLAY_CACHE_CAPACITY; i++) {
        if (cache->entries[i].used
                && strcmp(cache->entries[i].assertion_id, assertion_id) == 0) {
            return FACE_REPLAY_DUPLICATE;
        }
    }

    /* Pass 2: slot trống trước, rồi mới tới slot đã hết hạn. */
    for (size_t i = 0; i < FACE_REPLAY_CACHE_CAPACITY; i++) {
        if (!cache->entries[i].used) {
            memcpy(cache->entries[i].assertion_id, assertion_id, id_len + 1);
            cache->entries[i].expires_at_epoch = expires_at_epoch;
            cache->entries[i].used = true;
            return FACE_REPLAY_ACCEPTED;
        }
    }
    for (size_t i = 0; i < FACE_REPLAY_CACHE_CAPACITY; i++) {
        if (now_epoch_s > cache->entries[i].expires_at_epoch) {
            memcpy(cache->entries[i].assertion_id, assertion_id, id_len + 1);
            cache->entries[i].expires_at_epoch = expires_at_epoch;
            cache->entries[i].used = true;
            return FACE_REPLAY_ACCEPTED;
        }
    }

    /* Mọi slot còn active. Từ chối chứ không evict. */
    return FACE_REPLAY_FULL;
}
```

- [ ] **Step 6: Chạy test để xác nhận nó pass**

```bash
cd /home/huynn/smart_home/node_rfid_finger_print
rm -rf /tmp/access-node-tests
cmake -S test -B /tmp/access-node-tests
cmake --build /tmp/access-node-tests
ctest --test-dir /tmp/access-node-tests --output-on-failure -R face_unlock_tests
```

Expected: `face_unlock tests passed`

- [ ] **Step 7: Commit**

```bash
cd /home/huynn/smart_home
git add node_rfid_finger_print/include/face_replay_cache.h \
        node_rfid_finger_print/src/face_replay_cache.c \
        node_rfid_finger_print/test/test_face_unlock.c \
        node_rfid_finger_print/test/CMakeLists.txt
git commit -m "feat: add bounded Face Assertion replay cache that never evicts live entries"
```

---

## Task 7: Policy thuần — verify result thành sensor status và mã thô

Đây là chỗ đặt bản sửa lỗi so với spec §3.3. Tách ra khỏi `face_unlock.c` để nó host-test được: `face_unlock.c` kéo theo FreeRTOS và NVS nên không bao giờ vào ctest được.

**Files:**
- Create: `node_rfid_finger_print/include/face_unlock_policy.h`
- Create: `node_rfid_finger_print/src/face_unlock_policy.c`
- Modify: `node_rfid_finger_print/test/test_face_unlock.c`
- Modify: `node_rfid_finger_print/test/CMakeLists.txt`
- Test: `node_rfid_finger_print/test/test_face_unlock.c`

**Interfaces:**
- Consumes: `face_verify_result_t` (Task 3), `face_replay_status_t` (Task 6), `access_sensor_status_t` từ `access_authorization.h`.
- Produces:
  - `face_coarse_result_t { GRANTED=0, DENIED=1, TIMEOUT=2, TOO_LARGE=3, BUSY=4, UNAVAILABLE=5, ERROR=6 }`
  - `face_unlock_policy_t { access_sensor_status_t sensor_status; face_coarse_result_t coarse_result; }`
  - `face_unlock_policy_t face_unlock_policy_from_verify(face_verify_result_t verify, face_replay_status_t replay);`
  - `face_unlock_policy_t face_unlock_policy_unavailable(void);`
  - `face_unlock_policy_t face_unlock_policy_transport_failed(face_coarse_result_t coarse);`
  - `face_unlock_policy_t face_unlock_policy_relay_failed(void);`
  - `uint8_t face_unlock_policy_confidence(uint32_t score_ppm);`

- [ ] **Step 1: Viết test thất bại**

Thêm vào `node_rfid_finger_print/test/test_face_unlock.c`, sau `#include "face_replay_cache.h"`:

```c
#include "face_unlock_policy.h"
```

Và thêm các test này trước `main()`:

```c
/* ---- policy ---- */

static void test_successful_verify_yields_a_credential(void)
{
    face_unlock_policy_t policy =
            face_unlock_policy_from_verify(FACE_VERIFY_OK, FACE_REPLAY_ACCEPTED);
    assert(policy.sensor_status == ACCESS_SENSOR_CREDENTIAL);
    assert(policy.coarse_result == FACE_COARSE_GRANTED);
}

static void test_every_verify_failure_denies_rather_than_erroring(void)
{
    /* Spec §3.3 nói map verify fail sang ACCESS_SENSOR_MALFORMED. Sai:
     * access_authorization_evaluate biến MALFORMED thành ACCESS_RESULT_SENSOR_ERROR,
     * tức "đầu đọc hỏng", không phải "từ chối". Một token giả mạo là một lần từ
     * chối và phải được ghi nhận như vậy, nên dùng ACCESS_SENSOR_NO_MATCH. */
    const face_verify_result_t failures[] = {
        FACE_VERIFY_ERR_SIZE, FACE_VERIFY_ERR_SEGMENTS, FACE_VERIFY_ERR_PREFIX,
        FACE_VERIFY_ERR_BASE64, FACE_VERIFY_ERR_SCHEMA, FACE_VERIFY_ERR_UNKNOWN_KEY,
        FACE_VERIFY_ERR_SIGNATURE, FACE_VERIFY_ERR_ISSUER, FACE_VERIFY_ERR_AUDIENCE,
        FACE_VERIFY_ERR_CHALLENGE, FACE_VERIFY_ERR_EXPIRED, FACE_VERIFY_ERR_SKEW,
        FACE_VERIFY_ERR_MODEL, FACE_VERIFY_ERR_CALIBRATION, FACE_VERIFY_ERR_CLAIMS,
        FACE_VERIFY_ERR_PAD,
    };
    for (size_t i = 0; i < sizeof failures / sizeof failures[0]; i++) {
        face_unlock_policy_t policy =
                face_unlock_policy_from_verify(failures[i], FACE_REPLAY_ACCEPTED);
        assert(policy.sensor_status == ACCESS_SENSOR_NO_MATCH);
        assert(policy.coarse_result == FACE_COARSE_DENIED);
    }
}

static void test_replay_outcomes(void)
{
    face_unlock_policy_t duplicate =
            face_unlock_policy_from_verify(FACE_VERIFY_OK, FACE_REPLAY_DUPLICATE);
    assert(duplicate.sensor_status == ACCESS_SENSOR_NO_MATCH);
    assert(duplicate.coarse_result == FACE_COARSE_DENIED);

    face_unlock_policy_t full =
            face_unlock_policy_from_verify(FACE_VERIFY_OK, FACE_REPLAY_FULL);
    assert(full.sensor_status == ACCESS_SENSOR_NO_MATCH);
    assert(full.coarse_result == FACE_COARSE_BUSY);
}

static void test_verify_failure_wins_over_replay_success(void)
{
    /* Verifier chạy trước cache. Một token hỏng không bao giờ được ghi vào cache,
     * nên nó không được phép tiêu một slot. */
    face_unlock_policy_t policy =
            face_unlock_policy_from_verify(FACE_VERIFY_ERR_SIGNATURE, FACE_REPLAY_ACCEPTED);
    assert(policy.coarse_result == FACE_COARSE_DENIED);
}

static void test_node_level_faults_are_sensor_errors(void)
{
    /* Key chưa nạp hoặc chưa sync giờ: node chưa sẵn sàng chấm bất cứ thứ gì.
     * Đây là "đầu đọc hỏng", đúng nghĩa SENSOR_ERROR — khác hẳn từ chối. */
    face_unlock_policy_t unavailable = face_unlock_policy_unavailable();
    assert(unavailable.sensor_status == ACCESS_SENSOR_MISSING);
    assert(unavailable.coarse_result == FACE_COARSE_UNAVAILABLE);

    face_unlock_policy_t relay = face_unlock_policy_relay_failed();
    assert(relay.sensor_status == ACCESS_SENSOR_MISSING);
    assert(relay.coarse_result == FACE_COARSE_ERROR);
}

static void test_transport_failures_report_without_a_credential(void)
{
    face_unlock_policy_t timeout =
            face_unlock_policy_transport_failed(FACE_COARSE_TIMEOUT);
    assert(timeout.sensor_status == ACCESS_SENSOR_TIMEOUT);
    assert(timeout.coarse_result == FACE_COARSE_TIMEOUT);

    face_unlock_policy_t too_large =
            face_unlock_policy_transport_failed(FACE_COARSE_TOO_LARGE);
    assert(too_large.sensor_status == ACCESS_SENSOR_MALFORMED);
    assert(too_large.coarse_result == FACE_COARSE_TOO_LARGE);
}

static void test_confidence_scales_ppm_to_percent(void)
{
    assert(face_unlock_policy_confidence(0) == 0);
    assert(face_unlock_policy_confidence(812345) == 81);
    assert(face_unlock_policy_confidence(1000000) == 100);
    /* score_ppm đã được verifier chặn ở 1000000, nhưng policy vẫn kẹp lại để
     * một thay đổi sau này ở verifier không tràn được sang byte confidence. */
    assert(face_unlock_policy_confidence(5000000) == 100);
}
```

Thêm vào `main()` trước `printf(...)`:

```c
    test_successful_verify_yields_a_credential();
    test_every_verify_failure_denies_rather_than_erroring();
    test_replay_outcomes();
    test_verify_failure_wins_over_replay_success();
    test_node_level_faults_are_sensor_errors();
    test_transport_failures_report_without_a_credential();
    test_confidence_scales_ppm_to_percent();
```

Cập nhật target trong `node_rfid_finger_print/test/CMakeLists.txt` thành:

```cmake
add_executable(face_unlock_tests
    test_face_unlock.c
    ../src/face_replay_cache.c
    ../src/face_unlock_policy.c
)
```

- [ ] **Step 2: Chạy để xác nhận nó fail**

```bash
cd /home/huynn/smart_home/node_rfid_finger_print
rm -rf /tmp/access-node-tests
cmake -S test -B /tmp/access-node-tests
```

Expected: FAIL — `Cannot find source file: ../src/face_unlock_policy.c`

- [ ] **Step 3: Viết header**

Tạo `node_rfid_finger_print/include/face_unlock_policy.h`:

```c
#pragma once

#include <stdint.h>

#include "access_authorization.h"
#include "face_assertion_verify.h"
#include "face_replay_cache.h"

/* Mã thô duy nhất được phép lộ ra RESULT characteristic. Reason code chi tiết
 * (17 giá trị của face_verify_result_t) chỉ ở lại trong log cục bộ: nói cho
 * kẻ tấn công biết bước nào fail là dạy họ cách dò từng bước một. */
typedef enum {
    FACE_COARSE_GRANTED = 0,
    FACE_COARSE_DENIED = 1,
    FACE_COARSE_TIMEOUT = 2,
    FACE_COARSE_TOO_LARGE = 3,
    FACE_COARSE_BUSY = 4,
    FACE_COARSE_UNAVAILABLE = 5,
    FACE_COARSE_ERROR = 6,
} face_coarse_result_t;

typedef struct {
    access_sensor_status_t sensor_status;
    face_coarse_result_t coarse_result;
} face_unlock_policy_t;

/* Verifier chạy trước cache; verify khác OK thì replay bị bỏ qua.
 *
 * Sai lệch có ý thức so với spec §3.3: spec nói verify fail map sang
 * ACCESS_SENSOR_MALFORMED. Đọc access_authorization.c thì MALFORMED, MISSING và
 * TIMEOUT đều thành ACCESS_RESULT_SENSOR_ERROR — nghĩa "phần cứng đọc hỏng".
 * Một token giả mạo không phải phần cứng hỏng, nó là một lần từ chối, nên
 * dùng ACCESS_SENSOR_NO_MATCH để ra ACCESS_RESULT_DENIED. */
face_unlock_policy_t face_unlock_policy_from_verify(face_verify_result_t verify,
                                                    face_replay_status_t replay);

/* Node chưa nạp key hoặc chưa sync SNTP: chưa chấm được gì cả. */
face_unlock_policy_t face_unlock_policy_unavailable(void);

/* Transport bỏ dở (timeout ghép mảnh) hoặc payload vượt cap. Chưa có credential
 * nào tồn tại để chấm. coarse phải là FACE_COARSE_TIMEOUT hoặc
 * FACE_COARSE_TOO_LARGE; giá trị khác được quy về FACE_COARSE_ERROR. */
face_unlock_policy_t face_unlock_policy_transport_failed(face_coarse_result_t coarse);

/* Relay từ chối lệnh. Giống hệt nhánh RELAY_REQUEST_FAILED của
 * process_fingerprint_attempt trong main.c. */
face_unlock_policy_t face_unlock_policy_relay_failed(void);

/* score_ppm (0..1000000) thành phần trăm 0..100 cho record_access_attempt. */
uint8_t face_unlock_policy_confidence(uint32_t score_ppm);
```

- [ ] **Step 4: Viết implementation**

Tạo `node_rfid_finger_print/src/face_unlock_policy.c`:

```c
#include "face_unlock_policy.h"

face_unlock_policy_t face_unlock_policy_from_verify(face_verify_result_t verify,
                                                    face_replay_status_t replay)
{
    face_unlock_policy_t policy = {
        .sensor_status = ACCESS_SENSOR_NO_MATCH,
        .coarse_result = FACE_COARSE_DENIED,
    };
    if (verify != FACE_VERIFY_OK) {
        return policy;
    }
    switch (replay) {
    case FACE_REPLAY_ACCEPTED:
        policy.sensor_status = ACCESS_SENSOR_CREDENTIAL;
        policy.coarse_result = FACE_COARSE_GRANTED;
        break;
    case FACE_REPLAY_DUPLICATE:
        break;
    case FACE_REPLAY_FULL:
        policy.coarse_result = FACE_COARSE_BUSY;
        break;
    }
    return policy;
}

face_unlock_policy_t face_unlock_policy_unavailable(void)
{
    face_unlock_policy_t policy = {
        .sensor_status = ACCESS_SENSOR_MISSING,
        .coarse_result = FACE_COARSE_UNAVAILABLE,
    };
    return policy;
}

face_unlock_policy_t face_unlock_policy_transport_failed(face_coarse_result_t coarse)
{
    face_unlock_policy_t policy = {
        .sensor_status = ACCESS_SENSOR_MALFORMED,
        .coarse_result = FACE_COARSE_ERROR,
    };
    if (coarse == FACE_COARSE_TIMEOUT) {
        policy.sensor_status = ACCESS_SENSOR_TIMEOUT;
        policy.coarse_result = FACE_COARSE_TIMEOUT;
    } else if (coarse == FACE_COARSE_TOO_LARGE) {
        policy.coarse_result = FACE_COARSE_TOO_LARGE;
    }
    return policy;
}

face_unlock_policy_t face_unlock_policy_relay_failed(void)
{
    face_unlock_policy_t policy = {
        .sensor_status = ACCESS_SENSOR_MISSING,
        .coarse_result = FACE_COARSE_ERROR,
    };
    return policy;
}

uint8_t face_unlock_policy_confidence(uint32_t score_ppm)
{
    uint32_t percent = score_ppm / 10000u;
    return (uint8_t)(percent > 100u ? 100u : percent);
}
```

- [ ] **Step 5: Chạy test để xác nhận nó pass**

```bash
cd /home/huynn/smart_home/node_rfid_finger_print
rm -rf /tmp/access-node-tests
cmake -S test -B /tmp/access-node-tests
cmake --build /tmp/access-node-tests
ctest --test-dir /tmp/access-node-tests --output-on-failure
```

Expected: mọi target pass, gồm `face_unlock tests passed`

- [ ] **Step 6: Commit**

```bash
cd /home/huynn/smart_home
git add node_rfid_finger_print/include/face_unlock_policy.h \
        node_rfid_finger_print/src/face_unlock_policy.c \
        node_rfid_finger_print/test/test_face_unlock.c \
        node_rfid_finger_print/test/CMakeLists.txt
git commit -m "feat: map Face Assertion verification outcomes to access decisions"
```

---

## Task 8: Task `face_unlock` — challenge, verify, relay 5 giây, audit

Đây là task sở hữu quyết định mở cửa. Nó chạy trên `LOCAL_TASK_CORE`, còn GATT callback chạy trên core 0 (`CONFIG_BT_BLUEDROID_PINNED_TO_CORE=0`), nên mọi thứ đi qua queue. Callback BLE không bao giờ được chạm vào relay.

Ba lý do stack là 8192 chứ không phải 4096 như spec §3.3 phác: `face_payload_t` nằm trên stack của verifier (21 field, phần lớn là buffer 129 byte, ~2.6 KB), cộng 2048 byte buffer decode payload, cộng khung của chính task.

**Files:**
- Create: `node_rfid_finger_print/include/face_unlock.h`
- Create: `node_rfid_finger_print/src/face_unlock.c`
- Modify: `node_rfid_finger_print/src/Kconfig.projbuild`
- Modify: `node_rfid_finger_print/sdkconfig.defaults`
- Modify: `node_rfid_finger_print/src/main.c` (app_main, quanh dòng 1001-1019)
- Modify: `/home/huynn/smart_home/CONFIG_REQUIRED.md` (§4.2)
- Test: build firmware + `test/test_face_unlock.c` đã phủ phần logic thuần (Task 6, 7)

**Interfaces:**
- Consumes: `face_assertion_verify()`, `face_replay_cache_admit()`, `face_unlock_policy_*()`, `access_authorization_evaluate()`, `access_credential_hmac_sha256()`, `relay_hold_on_while_card_present()`, `relay_release_after_5000_ms()`, `relay_force_off()`, `ACCESS_CREDENTIAL_FACE`.
- Produces:
  - `typedef void (*face_unlock_result_fn)(face_coarse_result_t coarse, void *context);`
  - `typedef void (*face_unlock_report_fn)(access_result_t result, const char *credential_hash, uint8_t confidence, bool relay_commanded, void *context);`
  - `bool face_unlock_init(const face_unlock_hooks_t *hooks);`
  - `bool face_unlock_is_enabled(void);`
  - `bool face_unlock_issue_challenge(char *out_challenge, size_t out_size);`
  - `bool face_unlock_submit_token(const char *token, size_t token_len);`
  - `void face_unlock_report_transport_failure(face_coarse_result_t coarse);`

- [ ] **Step 1: Thêm option Kconfig**

Trong `node_rfid_finger_print/src/Kconfig.projbuild`, thêm ngay trước dòng `endmenu`:

```kconfig
    config ACCESS_FACE_UNLOCK
        bool "Enable BLE face unlock (Face Assertion v1)"
        default n
        help
            Expose a BLE GATT peripheral that accepts a signed Face Assertion and
            pulses the relay for the normal unlock duration. The node still makes
            the final decision: the face node only supplies one signed factor.
            Leave this off unless the assertion HMAC key has been provisioned into
            the access_auth NVS namespace.

    config ACCESS_FACE_PROTOTYPE_NO_PAD
        bool "Accept assertions whose PAD did not run (PROTOTYPE ONLY)"
        depends on ACCESS_FACE_UNLOCK
        default n
        help
            Accepts pad_result="not_run" in addition to "passed". This deliberately
            removes presentation-attack detection, so a printed photo or a phone
            screen can open the door. Enable only on a bench prototype. Never on a
            door that protects anything. pad_result="failed" is refused either way.

    config ACCESS_FACE_ISSUER_ID
        string "Expected Face Assertion issuer_id"
        depends on ACCESS_FACE_UNLOCK
        default "face-node-laptop"
        help
            Assertions from any other issuer are refused.

    config ACCESS_FACE_AUDIENCE_ID
        string "Expected Face Assertion audience_controller_id"
        depends on ACCESS_FACE_UNLOCK
        default "door_node_1"
        help
            Must equal the node_id provisioned in the storage NVS namespace.
            An assertion minted for a different door will not open this one.

    config ACCESS_FACE_KEY_ID
        string "Expected Face Assertion key_id"
        depends on ACCESS_FACE_UNLOCK
        default "face-key-1"
        help
            Names the HMAC key stored at access_auth/face_hmac_key. The node never
            fetches a key based on a key_id received over the air; this is only an
            allowlist check.

    config ACCESS_FACE_MODEL_SHA256
        string "Pinned SHA-256 of the recognition model"
        depends on ACCESS_FACE_UNLOCK
        default ""
        help
            64 lowercase hex characters. Empty means no assertion can ever pass,
            which is the correct default: an unpinned model is an unverified model.

    config ACCESS_FACE_CALIBRATION_ID
        string "Pinned calibration_id of the threshold artifact"
        depends on ACCESS_FACE_UNLOCK
        default ""
        help
            Canonical lowercase UUID. Empty means no assertion can ever pass.
            Rotating the calibration requires a deliberate firmware change.

    config ACCESS_FACE_FAIL_LOCKOUT_COUNT
        int "Consecutive failures before dropping the BLE link"
        depends on ACCESS_FACE_UNLOCK
        range 5 10
        default 8
        help
            After this many consecutive non-granted results the node disconnects
            the central and refuses new connections for 30 seconds.
```

- [ ] **Step 2: Bật option trong sdkconfig.defaults**

Thêm vào cuối `node_rfid_finger_print/sdkconfig.defaults`:

```
CONFIG_BT_GATTS_ENABLE=y
CONFIG_ACCESS_FACE_UNLOCK=y
CONFIG_ACCESS_FACE_PROTOTYPE_NO_PAD=y
CONFIG_ACCESS_FACE_FAIL_LOCKOUT_COUNT=8
```

`CONFIG_BT_GATTS_ENABLE=y` đã có sẵn trong sdkconfig sinh ra (dòng 617) nhờ default của ESP-IDF, nhưng chưa được ghi ở `sdkconfig.defaults`. Ghi tường minh để một lần `rm sdkconfig.*` không âm thầm tắt GATT server.

`CONFIG_ACCESS_FACE_MODEL_SHA256` và `CONFIG_ACCESS_FACE_CALIBRATION_ID` cố tình KHÔNG có ở đây: giá trị của chúng chỉ biết sau khi calibration chạy (Task 17), và default rỗng giữ node fail-closed cho tới lúc đó.

- [ ] **Step 3: Viết header**

Tạo `node_rfid_finger_print/include/face_unlock.h`:

```c
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "access_control_pipeline.h"
#include "face_unlock_policy.h"

/* Được gọi khi một lần thử đã có kết luận. Chạy trên core của face_unlock task,
 * KHÔNG phải core của Bluedroid, nên hiện thực phải an toàn khi gọi chéo core.
 * esp_ble_gatts_send_indicate an toàn cho việc này. */
typedef void (*face_unlock_result_fn)(face_coarse_result_t coarse, void *context);

/* Ghi audit. credential_hash là chuỗi "sha256:<64 hex>" — không bao giờ là
 * subject_id thô. main.c bọc record_access_attempt qua đây vì hàm đó static. */
typedef void (*face_unlock_report_fn)(access_result_t result, const char *credential_hash,
                                      uint8_t confidence, bool relay_commanded,
                                      void *context);

typedef struct {
    face_unlock_result_fn on_result;
    face_unlock_report_fn on_report;
    void *context;
} face_unlock_hooks_t;

/* Nạp key từ NVS, khởi tạo cache và tạo task. Trả false nếu key chưa được
 * provision — node chạy tiếp bình thường, chỉ là không có face unlock. */
bool face_unlock_init(const face_unlock_hooks_t *hooks);

bool face_unlock_is_enabled(void);

/* Sinh challenge mới, single-use, hạn 15 giây. Gọi được từ GATT callback.
 * out_size phải >= FACE_ASSERTION_CHALLENGE_MAX + 1. */
bool face_unlock_issue_challenge(char *out_challenge, size_t out_size);

/* Đưa token vào hàng đợi cho task xử lý. Trả về ngay; kết quả tới qua
 * on_result. false nghĩa là đang bận hoặc face unlock chưa bật. */
bool face_unlock_submit_token(const char *token, size_t token_len);

/* Transport bỏ dở: ghi audit một lần từ chối, không đụng tới relay. */
void face_unlock_report_transport_failure(face_coarse_result_t coarse);
```

- [ ] **Step 4: Viết implementation**

Tạo `node_rfid_finger_print/src/face_unlock.c`:

```c
#include "face_unlock.h"

#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#include "access_authorization.h"
#include "access_credential_privacy.h"
#include "face_assertion_verify.h"
#include "face_replay_cache.h"
#include "relay.h"

#define TAG "FACE_UNLOCK"

#define AUTH_NAMESPACE "access_auth"
#define FACE_KEY_NAME "face_hmac_key"

#define FACE_TASK_STACK 8192
/* Cùng mức với reader task (5). Nếu main.c dùng macro có tên cho mức này thì
 * dùng macro đó thay cho số. */
#define FACE_TASK_PRIORITY 5
#define FACE_TASK_CORE 1

/* Cap của transport, nhỏ hơn cap 8192 của protocol. Một token thật dài 936 byte;
 * 1536 chừa chỗ cho identifier dài hơn mà không cho phép ai bơm 8 KB vào RAM. */
#define FACE_TOKEN_TRANSPORT_MAX 1536

#define FACE_CHALLENGE_RANDOM_BYTES 16
#define FACE_CHALLENGE_LIFETIME_US (15 * 1000 * 1000)
#define FACE_MAX_TTL_SECONDS 5
#define FACE_MAX_SKEW_SECONDS 2

/* 2026-01-01T00:00:00Z. Trước mốc này đồng hồ chưa được SNTP set, và mọi phép
 * so hạn dùng đều vô nghĩa. Fail-closed thay vì đoán. */
#define FACE_MIN_VALID_EPOCH 1767225600LL

typedef struct {
    size_t length;
    char token[FACE_TOKEN_TRANSPORT_MAX + 1];
} face_token_message_t;

static face_unlock_hooks_t s_hooks;
static bool s_enabled;
static uint8_t s_key[ACCESS_HMAC_KEY_SIZE];
static QueueHandle_t s_token_queue;
static SemaphoreHandle_t s_challenge_mutex;
static face_replay_cache_t s_replay_cache;

static char s_challenge[FACE_ASSERTION_CHALLENGE_MAX + 1];
static int64_t s_challenge_deadline_us;
static bool s_challenge_active;

/* ---------- helpers ---------- */

static void secure_clear(void *buffer, size_t length)
{
    volatile uint8_t *cursor = (volatile uint8_t *)buffer;
    while (length-- > 0) {
        *cursor++ = 0;
    }
}

static bool key_is_nonzero(const uint8_t *key, size_t length)
{
    uint8_t accumulator = 0;
    for (size_t i = 0; i < length; i++) {
        accumulator |= key[i];
    }
    return accumulator != 0;
}

static bool load_assertion_key(void)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(AUTH_NAMESPACE, NVS_READONLY, &handle);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "namespace %s unavailable (%s)", AUTH_NAMESPACE, esp_err_to_name(err));
        return false;
    }
    size_t length = sizeof s_key;
    err = nvs_get_blob(handle, FACE_KEY_NAME, s_key, &length);
    nvs_close(handle);
    if (err != ESP_OK || length != sizeof s_key || !key_is_nonzero(s_key, sizeof s_key)) {
        secure_clear(s_key, sizeof s_key);
        ESP_LOGW(TAG, "%s missing or invalid; face unlock stays disabled", FACE_KEY_NAME);
        return false;
    }
    return true;
}

static void b64url_encode(const uint8_t *data, size_t length, char *out)
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    size_t written = 0;
    uint32_t accumulator = 0;
    int bits = 0;
    for (size_t i = 0; i < length; i++) {
        accumulator = (accumulator << 8) | data[i];
        bits += 8;
        while (bits >= 6) {
            bits -= 6;
            out[written++] = alphabet[(accumulator >> bits) & 0x3Fu];
        }
    }
    if (bits > 0) {
        out[written++] = alphabet[(accumulator << (6 - bits)) & 0x3Fu];
    }
    out[written] = '\0';
}

/* Lấy challenge đang active rồi vô hiệu hoá nó ngay: single-use kể cả khi
 * verify thất bại sau đó. */
static bool take_active_challenge(char *out, size_t out_size)
{
    bool available = false;
    if (xSemaphoreTake(s_challenge_mutex, portMAX_DELAY) != pdTRUE) {
        return false;
    }
    if (s_challenge_active && esp_timer_get_time() <= s_challenge_deadline_us) {
        snprintf(out, out_size, "%s", s_challenge);
        available = true;
    }
    s_challenge_active = false;
    secure_clear(s_challenge, sizeof s_challenge);
    xSemaphoreGive(s_challenge_mutex);
    return available;
}

/* ---------- audit ---------- */

static void report(access_result_t result, const char *credential_hash,
                   uint8_t confidence, bool relay_commanded)
{
    if (s_hooks.on_report != NULL) {
        s_hooks.on_report(result, credential_hash, confidence, relay_commanded,
                s_hooks.context);
    }
}

static void deliver(face_coarse_result_t coarse)
{
    if (s_hooks.on_result != NULL) {
        s_hooks.on_result(coarse, s_hooks.context);
    }
}

/* ---------- xử lý một token ---------- */

static void handle_token(const face_token_message_t *message)
{
    char challenge[FACE_ASSERTION_CHALLENGE_MAX + 1];
    bool have_challenge = take_active_challenge(challenge, sizeof challenge);

    int64_t now_epoch = (int64_t)time(NULL);
    if (now_epoch < FACE_MIN_VALID_EPOCH) {
        /* Chưa sync SNTP. Không thể chấm hạn dùng, nên không chấm gì cả. */
        face_unlock_policy_t policy = face_unlock_policy_unavailable();
        ESP_LOGW(TAG, "refused: clock not synced");
        report(access_authorization_evaluate(policy.sensor_status, false).result,
                NULL, 0, false);
        deliver(policy.coarse_result);
        return;
    }

    face_verify_params_t params = {
        .key = s_key,
        .key_len = sizeof s_key,
        .expected_key_id = CONFIG_ACCESS_FACE_KEY_ID,
        .expected_issuer_id = CONFIG_ACCESS_FACE_ISSUER_ID,
        .expected_audience_controller_id = CONFIG_ACCESS_FACE_AUDIENCE_ID,
        .active_challenge_id = have_challenge ? challenge : NULL,
        .expected_model_sha256 = CONFIG_ACCESS_FACE_MODEL_SHA256,
        .expected_calibration_id = CONFIG_ACCESS_FACE_CALIBRATION_ID,
        .now_epoch_s = now_epoch,
        .maximum_ttl_seconds = FACE_MAX_TTL_SECONDS,
        .maximum_clock_skew_seconds = FACE_MAX_SKEW_SECONDS,
#ifdef CONFIG_ACCESS_FACE_PROTOTYPE_NO_PAD
        .allow_prototype_pad = true,
#else
        .allow_prototype_pad = false,
#endif
    };

    face_verify_claims_t claims;
    face_verify_result_t verify =
            face_assertion_verify(message->token, message->length, &params, &claims);

    face_replay_status_t replay = FACE_REPLAY_ACCEPTED;
    if (verify == FACE_VERIFY_OK) {
        replay = face_replay_cache_admit(&s_replay_cache, claims.assertion_id,
                claims.expires_at_epoch, now_epoch);
    }

    face_unlock_policy_t policy = face_unlock_policy_from_verify(verify, replay);

    char credential_hash[ACCESS_HASH_STRING_SIZE];
    const char *hash_for_audit = NULL;
    if (verify == FACE_VERIFY_OK) {
        /* Hash subject_id để bản ghi audit không chứa PII. Dùng chung key với
         * assertion: hash một chiều, không rời khỏi thiết bị, và không làm yếu
         * đi phép kiểm HMAC-SHA256 nào cả. */
        if (access_credential_hmac_sha256((const uint8_t *)claims.subject_id,
                strlen(claims.subject_id), s_key, sizeof s_key,
                credential_hash, sizeof credential_hash) == 0) {
            hash_for_audit = credential_hash;
        }
    }

    bool allowlisted = (policy.sensor_status == ACCESS_SENSOR_CREDENTIAL)
            && hash_for_audit != NULL;
    access_authorization_decision_t decision =
            access_authorization_evaluate(policy.sensor_status, allowlisted);

    bool relay_commanded = false;
    face_coarse_result_t coarse = policy.coarse_result;
    if (decision.should_unlock) {
        /* Cùng trình tự với process_fingerprint_attempt ở main.c:294-326. */
        relay_request_result_t hold = relay_hold_on_while_card_present();
        if (hold == RELAY_REQUEST_FAILED) {
            decision.result = ACCESS_RESULT_SENSOR_ERROR;
            coarse = FACE_COARSE_ERROR;
            relay_force_off();
        } else {
            relay_request_result_t release = relay_release_after_5000_ms();
            if (release == RELAY_REQUEST_FAILED) {
                decision.result = ACCESS_RESULT_SENSOR_ERROR;
                coarse = FACE_COARSE_ERROR;
                relay_force_off();
            } else {
                relay_commanded = true;
            }
        }
    }

    /* Log reason code và 8 ký tự đầu của hash. Không bao giờ log token,
     * subject_id đầy đủ, hay key. */
    ESP_LOGI(TAG, "assertion %.8s verify=%s replay=%d result=%d",
            (verify == FACE_VERIFY_OK) ? claims.assertion_id : "--------",
            face_verify_result_name(verify), (int)replay, (int)decision.result);

    report(decision.result, hash_for_audit,
            face_unlock_policy_confidence(verify == FACE_VERIFY_OK ? claims.score_ppm : 0),
            relay_commanded);
    deliver(coarse);

    secure_clear(&claims, sizeof claims);
}

static void face_unlock_task(void *argument)
{
    (void)argument;
    static face_token_message_t message;
    for (;;) {
        if (xQueueReceive(s_token_queue, &message, portMAX_DELAY) == pdTRUE) {
            handle_token(&message);
            secure_clear(&message, sizeof message);
        }
    }
}

/* ---------- public API ---------- */

bool face_unlock_init(const face_unlock_hooks_t *hooks)
{
#ifndef CONFIG_ACCESS_FACE_UNLOCK
    (void)hooks;
    return false;
#else
    if (s_enabled || hooks == NULL) {
        return s_enabled;
    }
    if (!load_assertion_key()) {
        return false;
    }
    s_challenge_mutex = xSemaphoreCreateMutex();
    s_token_queue = xQueueCreate(1, sizeof(face_token_message_t));
    if (s_challenge_mutex == NULL || s_token_queue == NULL) {
        secure_clear(s_key, sizeof s_key);
        ESP_LOGE(TAG, "out of memory; face unlock stays disabled");
        return false;
    }
    face_replay_cache_reset(&s_replay_cache);
    s_hooks = *hooks;

    BaseType_t created = xTaskCreatePinnedToCore(face_unlock_task, "face_unlock",
            FACE_TASK_STACK, NULL, FACE_TASK_PRIORITY, NULL, FACE_TASK_CORE);
    if (created != pdPASS) {
        secure_clear(s_key, sizeof s_key);
        ESP_LOGE(TAG, "cannot create face_unlock task");
        return false;
    }
#ifdef CONFIG_ACCESS_FACE_PROTOTYPE_NO_PAD
    ESP_LOGW(TAG, "PROTOTYPE: assertions without PAD are accepted; a photo can open this door");
#endif
    s_enabled = true;
    return true;
#endif
}

bool face_unlock_is_enabled(void)
{
    return s_enabled;
}

bool face_unlock_issue_challenge(char *out_challenge, size_t out_size)
{
    if (!s_enabled || out_challenge == NULL
            || out_size < FACE_ASSERTION_CHALLENGE_MAX + 1) {
        return false;
    }
    uint8_t random_bytes[FACE_CHALLENGE_RANDOM_BYTES];
    esp_fill_random(random_bytes, sizeof random_bytes);

    if (xSemaphoreTake(s_challenge_mutex, portMAX_DELAY) != pdTRUE) {
        return false;
    }
    b64url_encode(random_bytes, sizeof random_bytes, s_challenge);
    s_challenge_deadline_us = esp_timer_get_time() + FACE_CHALLENGE_LIFETIME_US;
    s_challenge_active = true;
    snprintf(out_challenge, out_size, "%s", s_challenge);
    xSemaphoreGive(s_challenge_mutex);

    secure_clear(random_bytes, sizeof random_bytes);
    return true;
}

bool face_unlock_submit_token(const char *token, size_t token_len)
{
    if (!s_enabled || token == NULL || token_len == 0
            || token_len > FACE_TOKEN_TRANSPORT_MAX) {
        return false;
    }
    static face_token_message_t staging;
    memcpy(staging.token, token, token_len);
    staging.token[token_len] = '\0';
    staging.length = token_len;

    /* Không chờ: callback GATT chạy trên core 0 và không được block. Queue đầy
     * nghĩa là đang có một lần verify chạy dở. */
    BaseType_t sent = xQueueSend(s_token_queue, &staging, 0);
    secure_clear(&staging, sizeof staging);
    return sent == pdTRUE;
}

void face_unlock_report_transport_failure(face_coarse_result_t coarse)
{
    if (!s_enabled) {
        return;
    }
    face_unlock_policy_t policy = face_unlock_policy_transport_failed(coarse);
    access_authorization_decision_t decision =
            access_authorization_evaluate(policy.sensor_status, false);
    ESP_LOGW(TAG, "transport failure, coarse=%d", (int)policy.coarse_result);
    report(decision.result, NULL, 0, false);
    deliver(policy.coarse_result);
}
```

- [ ] **Step 5: Wiring trong `main.c`**

Thêm include cạnh các include khác ở đầu `node_rfid_finger_print/src/main.c`:

```c
#include "face_unlock.h"
```

Thêm hai hook và một hàm khởi tạo ngay trước `app_main` (dòng 952):

```c
#ifdef CONFIG_ACCESS_FACE_UNLOCK
static void face_unlock_on_report(access_result_t result, const char *credential_hash,
                                  uint8_t confidence, bool relay_commanded, void *context)
{
    (void)context;
    record_access_attempt(ACCESS_CREDENTIAL_FACE, result, credential_hash, confidence,
            relay_commanded);
}

static void face_unlock_on_result(face_coarse_result_t coarse, void *context)
{
    (void)context;
    face_gatt_publish_result(coarse);
}

static void start_face_unlock(void)
{
    static const face_unlock_hooks_t hooks = {
        .on_result = face_unlock_on_result,
        .on_report = face_unlock_on_report,
        .context = NULL,
    };
    if (!face_unlock_init(&hooks)) {
        ESP_LOGW(TAG, "face unlock unavailable");
    }
}
#endif
```

Gọi nó trong `app_main`, ngay sau các `xTaskCreatePinnedToCore` hiện có (sau dòng 1019):

```c
#ifdef CONFIG_ACCESS_FACE_UNLOCK
    start_face_unlock();
#endif
```

`face_gatt_publish_result` và include `face_gatt.h` được thêm ở Task 9. Ở Task 8 hãy tạm để `face_unlock_on_result` chỉ log:

```c
static void face_unlock_on_result(face_coarse_result_t coarse, void *context)
{
    (void)context;
    ESP_LOGI(TAG, "face unlock coarse result %d", (int)coarse);
}
```

Task 9 sẽ thay thân hàm này bằng lời gọi `face_gatt_publish_result(coarse)`.

- [ ] **Step 6: Ghi lại yêu cầu provisioning**

Trong `/home/huynn/smart_home/CONFIG_REQUIRED.md`, §4.2, thêm một dòng vào bảng key của namespace `access_auth`:

```
face_hmac_key,data,hex2bin,TODO_USER_CONFIG
```

Và thêm ngay dưới bảng đó:

```markdown
Sinh khoá assertion (32 byte, KHÁC với `hmac_key` và khác master key AES-GCM
của template sinh trắc học):

```bash
openssl rand -hex 32
```

Cùng giá trị đó, ở dạng base64, đi vào `controller_link.hmac_key_file` phía
laptop. Đây là khoá dùng chung giữa đúng hai bên và không được đưa vào git.
```

- [ ] **Step 7: Build firmware**

```bash
cd /home/huynn/smart_home/node_rfid_finger_print
~/.platformio/penv/bin/pio run -e esp32-s3-devkitc-1
```

Expected: `SUCCESS`, và log build hiển thị `face_unlock.c`, `face_assertion_verify.c`, `face_replay_cache.c`, `face_unlock_policy.c` được biên dịch (`src/CMakeLists.txt` glob `src/*.*` nên không cần sửa file build).

- [ ] **Step 8: Chạy lại host test**

```bash
cd /home/huynn/smart_home/node_rfid_finger_print
ctest --test-dir /tmp/access-node-tests --output-on-failure
```

Expected: mọi target vẫn pass

- [ ] **Step 9: Commit**

```bash
cd /home/huynn/smart_home
git add node_rfid_finger_print/include/face_unlock.h \
        node_rfid_finger_print/src/face_unlock.c \
        node_rfid_finger_print/src/Kconfig.projbuild \
        node_rfid_finger_print/sdkconfig.defaults \
        node_rfid_finger_print/src/main.c \
        CONFIG_REQUIRED.md
git commit -m "feat: add face unlock task that verifies assertions and pulses the relay"
```

---

## Task 9: GATT peripheral `face_gatt` — advertise, challenge, chunked token, kết quả

Task này chỉ làm transport. Nó không bao giờ chạm relay, không bao giờ quyết định, và không bao giờ verify. Nó nhận byte, ráp lại, đẩy sang `face_unlock`, rồi trả về một mã thô.

**Một phát hiện chặn đường phải xử lý trước.** `sdkconfig.esp32-s3-devkitc-1` dòng 824 ghi `# CONFIG_BT_BLE_42_FEATURES_SUPPORTED is not set`. Khi option đó tắt, toàn bộ API advertising legacy (`esp_ble_gap_config_adv_data`, `esp_ble_gap_start_advertising`, `esp_ble_adv_params_t`) **không được biên dịch vào** — chỉ còn API extended advertising của BLE 5.0. Task này bật lại 4.2. Legacy advertising là thứ mọi BlueZ central quét thấy mà không cần cấu hình gì, còn extended advertising thì không phải stack nào cũng scan mặc định. Bật 4.2 cạnh 5.0 là cấu hình bình thường trên ESP32-S3.

**Files:**
- Create: `node_rfid_finger_print/include/face_gatt.h`
- Create: `node_rfid_finger_print/src/face_gatt.c`
- Create: `/home/huynn/smart_home/docs/BLE_UUID_REGISTRY.md`
- Modify: `node_rfid_finger_print/sdkconfig.defaults`
- Modify: `node_rfid_finger_print/src/main.c` (`network_supervisor_task` quanh dòng 893-936, và `face_unlock_on_result`)
- Test: build firmware; kiểm chứng trên phần cứng ở Task 17

**Interfaces:**
- Consumes: `face_unlock_issue_challenge()`, `face_unlock_submit_token()`, `face_unlock_report_transport_failure()`, `face_unlock_is_enabled()`, `face_coarse_result_t`.
- Produces:
  - `bool face_gatt_init(void);`
  - `void face_gatt_publish_result(face_coarse_result_t coarse);`

- [ ] **Step 1: Bật BLE 4.2 features và build lại sdkconfig**

Thêm vào `node_rfid_finger_print/sdkconfig.defaults`:

```
CONFIG_BT_BLE_42_FEATURES_SUPPORTED=y
```

Rồi tái sinh sdkconfig và xác nhận:

```bash
cd /home/huynn/smart_home/node_rfid_finger_print
rm -f sdkconfig.esp32-s3-devkitc-1
~/.platformio/penv/bin/pio run -e esp32-s3-devkitc-1
grep -nE 'CONFIG_BT_BLE_42_FEATURES_SUPPORTED|CONFIG_BT_GATTS_ENABLE|CONFIG_BT_BLUEDROID_PINNED_TO_CORE' sdkconfig.esp32-s3-devkitc-1
```

Expected: ba dòng, `CONFIG_BT_BLE_42_FEATURES_SUPPORTED=y`, `CONFIG_BT_GATTS_ENABLE=y`, `CONFIG_BT_BLUEDROID_PINNED_TO_CORE=0`.

Dòng thứ ba là lý do mọi thứ trong file này đi qua queue: callback GATT chạy trên core 0, `face_unlock` chạy trên core 1.

- [ ] **Step 2: Ghi registry UUID**

Tạo `/home/huynn/smart_home/docs/BLE_UUID_REGISTRY.md`:

```markdown
# BLE identifier registry

Mọi UUID 128-bit tự định nghĩa trong smart home dùng chung một base và khác
nhau ở 32 bit đầu. Nhìn một UUID là biết nó thuộc dự án nào và slot nào, thay
vì bốn UUID ngẫu nhiên rời rạc không ai kiểm chứng được là có đụng nhau không.

**Base:** `0000XXXX-5348-4453-9a1e-3f7c6b204d81`

`5348 4453` là ASCII `SHDS` (Smart Home Door Service). Phần còn lại sinh ngẫu
nhiên một lần và cố định từ đây.

## Slot đã cấp

| Slot | UUID | Dùng cho | Thuộc tính |
|------|------|----------|-----------|
| 0x0001 | `00000001-5348-4453-9a1e-3f7c6b204d81` | Face Unlock service | primary service |
| 0x0002 | `00000002-5348-4453-9a1e-3f7c6b204d81` | Challenge | read |
| 0x0003 | `00000003-5348-4453-9a1e-3f7c6b204d81` | Token submit | write |
| 0x0004 | `00000004-5348-4453-9a1e-3f7c6b204d81` | Result | read, notify |

Slot `0x0005`–`0xFFFF` còn trống. Cấp slot bằng cách thêm dòng vào bảng này
trong cùng commit với code dùng nó.

## Định danh BLE khác đang tồn tại trong hệ thống

| Nơi dùng | Định danh | Ghi chú |
|----------|-----------|---------|
| BLE Mesh mọi node | Company ID `0x02E5` (CID_ESP) | vendor model, không phải GATT |
| BLE Mesh provisioning | PB-ADV và PB-GATT | dùng UUID chuẩn Mesh của SIG |
| Tên GAP | chưa node nào set trước Phase 1 | Face Unlock là nơi đầu tiên |

Không có va chạm: BLE Mesh không dùng UUID 128-bit tự chế, còn ba node kia
không chạy GATT server nào.

## Tên GAP

`SH-<8 hex>` với 8 hex là 4 byte đầu của `SHA-256(audience_controller_id)`.
Tên không mang node_id thô, nên quét BLE ở hành lang không đọc được sơ đồ
đặt tên nội bộ, nhưng vẫn ổn định để một laptop cụ thể nhắm đúng một cửa.
```

- [ ] **Step 3: Viết header**

Tạo `node_rfid_finger_print/include/face_gatt.h`:

```c
#pragma once

#include <stdbool.h>

#include "face_unlock_policy.h"

/* Khởi tạo controller BT, Bluedroid, GATT server và bắt đầu advertising.
 * Chỉ gọi khi node đã provisioned (nhánh không chạy BLE Mesh) và
 * face_unlock_is_enabled() trả true. Idempotent. */
bool face_gatt_init(void);

/* Gửi notify kết quả thô về central. An toàn khi gọi từ core khác. */
void face_gatt_publish_result(face_coarse_result_t coarse);
```

- [ ] **Step 4: Viết implementation**

Tạo `node_rfid_finger_print/src/face_gatt.c`:

```c
#include "face_gatt.h"

#include <stdio.h>
#include <string.h>

#include "esp_bt.h"
#include "esp_bt_defs.h"
#include "esp_bt_main.h"
#include "esp_gap_ble_api.h"
#include "esp_gatt_common_api.h"
#include "esp_gatt_defs.h"
#include "esp_gatts_api.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mbedtls/sha256.h"
#include "sdkconfig.h"

#include "face_assertion_verify.h"
#include "face_unlock.h"

#define TAG "FACE_GATT"

#define FACE_SVC_INST_ID 0
#define FACE_APP_ID 0x46
#define FACE_LOCAL_MTU 517
/* Dưới mức này một chunk chở được quá ít byte để 936 byte token về kịp trước
 * khi challenge hết hạn. Từ chối thẳng thay vì bò chậm rồi timeout. */
#define FACE_MIN_MTU 100

#define FACE_REASSEMBLY_MAX 1536
#define FACE_BEGIN_TIMEOUT_US (3 * 1000 * 1000)
#define FACE_LOCKOUT_US (30 * 1000 * 1000)

#define FACE_OPCODE_BEGIN 0x01u
#define FACE_OPCODE_CHUNK 0x02u
#define FACE_OPCODE_COMMIT 0x03u

#define FACE_RESULT_FRAME_VERSION 0x01u

/* 0000XXXX-5348-4453-9a1e-3f7c6b204d81 ở dạng little-endian mà Bluedroid dùng.
 * Bốn byte cuối là slot; xem docs/BLE_UUID_REGISTRY.md. */
#define FACE_UUID128(slot_low)                                                     \
    {                                                                              \
        0x81, 0x4d, 0x20, 0x6b, 0x7c, 0x3f, 0x1e, 0x9a,                            \
        0x53, 0x44, 0x48, 0x53, (slot_low), 0x00, 0x00, 0x00                       \
    }

static const uint8_t s_service_uuid[16] = FACE_UUID128(0x01);
static const uint8_t s_challenge_uuid[16] = FACE_UUID128(0x02);
static const uint8_t s_token_uuid[16] = FACE_UUID128(0x03);
static const uint8_t s_result_uuid[16] = FACE_UUID128(0x04);

enum {
    FACE_IDX_SVC,
    FACE_IDX_CHALLENGE_CHAR,
    FACE_IDX_CHALLENGE_VAL,
    FACE_IDX_TOKEN_CHAR,
    FACE_IDX_TOKEN_VAL,
    FACE_IDX_RESULT_CHAR,
    FACE_IDX_RESULT_VAL,
    FACE_IDX_RESULT_CFG,
    FACE_IDX_COUNT,
};

static const uint16_t primary_service_uuid = ESP_GATT_UUID_PRI_SERVICE;
static const uint16_t character_declaration_uuid = ESP_GATT_UUID_CHAR_DECLARE;
static const uint16_t character_client_config_uuid = ESP_GATT_UUID_CHAR_CLIENT_CONFIG;
static const uint8_t char_prop_read = ESP_GATT_CHAR_PROP_BIT_READ;
static const uint8_t char_prop_write = ESP_GATT_CHAR_PROP_BIT_WRITE;
static const uint8_t char_prop_read_notify =
        ESP_GATT_CHAR_PROP_BIT_READ | ESP_GATT_CHAR_PROP_BIT_NOTIFY;

static uint8_t s_challenge_value[FACE_ASSERTION_CHALLENGE_MAX + 1];
static uint8_t s_token_value[1];
static uint8_t s_result_value[2] = { FACE_RESULT_FRAME_VERSION, FACE_COARSE_UNAVAILABLE };
static uint8_t s_result_ccc[2] = { 0x00, 0x00 };

static const esp_gatts_attr_db_t s_gatt_db[FACE_IDX_COUNT] = {
    [FACE_IDX_SVC] = { { ESP_GATT_AUTO_RSP },
        { ESP_UUID_LEN_16, (uint8_t *)&primary_service_uuid, ESP_GATT_PERM_READ,
          sizeof(s_service_uuid), sizeof(s_service_uuid), (uint8_t *)s_service_uuid } },

    [FACE_IDX_CHALLENGE_CHAR] = { { ESP_GATT_AUTO_RSP },
        { ESP_UUID_LEN_16, (uint8_t *)&character_declaration_uuid, ESP_GATT_PERM_READ,
          sizeof(uint8_t), sizeof(uint8_t), (uint8_t *)&char_prop_read } },
    /* RSP_BY_APP: mỗi lần đọc phải sinh challenge mới, không phục vụ từ cache. */
    [FACE_IDX_CHALLENGE_VAL] = { { ESP_GATT_RSP_BY_APP },
        { ESP_UUID_LEN_128, (uint8_t *)s_challenge_uuid, ESP_GATT_PERM_READ,
          sizeof(s_challenge_value), 0, s_challenge_value } },

    [FACE_IDX_TOKEN_CHAR] = { { ESP_GATT_AUTO_RSP },
        { ESP_UUID_LEN_16, (uint8_t *)&character_declaration_uuid, ESP_GATT_PERM_READ,
          sizeof(uint8_t), sizeof(uint8_t), (uint8_t *)&char_prop_write } },
    [FACE_IDX_TOKEN_VAL] = { { ESP_GATT_RSP_BY_APP },
        { ESP_UUID_LEN_128, (uint8_t *)s_token_uuid, ESP_GATT_PERM_WRITE,
          FACE_LOCAL_MTU, 0, s_token_value } },

    [FACE_IDX_RESULT_CHAR] = { { ESP_GATT_AUTO_RSP },
        { ESP_UUID_LEN_16, (uint8_t *)&character_declaration_uuid, ESP_GATT_PERM_READ,
          sizeof(uint8_t), sizeof(uint8_t), (uint8_t *)&char_prop_read_notify } },
    [FACE_IDX_RESULT_VAL] = { { ESP_GATT_AUTO_RSP },
        { ESP_UUID_LEN_128, (uint8_t *)s_result_uuid, ESP_GATT_PERM_READ,
          sizeof(s_result_value), sizeof(s_result_value), s_result_value } },
    [FACE_IDX_RESULT_CFG] = { { ESP_GATT_AUTO_RSP },
        { ESP_UUID_LEN_16, (uint8_t *)&character_client_config_uuid,
          ESP_GATT_PERM_READ | ESP_GATT_PERM_WRITE,
          sizeof(s_result_ccc), sizeof(s_result_ccc), s_result_ccc } },
};

/* ---------- state ---------- */

static bool s_started;
static uint16_t s_handles[FACE_IDX_COUNT];
static esp_gatt_if_t s_gatts_if = ESP_GATT_IF_NONE;
static uint16_t s_conn_id;
static bool s_connected;
static uint16_t s_mtu = 23;

static SemaphoreHandle_t s_lock;
static esp_timer_handle_t s_begin_timer;

static uint8_t s_reassembly[FACE_REASSEMBLY_MAX + 1];
static size_t s_reassembly_len;
static size_t s_expected_len;
static uint8_t s_next_seq;
static bool s_in_transfer;

static uint32_t s_consecutive_failures;
static int64_t s_lockout_until_us;

static bool s_adv_data_ready;
static bool s_scan_rsp_ready;

static esp_ble_adv_params_t s_adv_params = {
    .adv_int_min = 0x20,
    .adv_int_max = 0x40,
    .adv_type = ADV_TYPE_IND,
    .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
    .channel_map = ADV_CHNL_ALL,
    .adv_filter_policy = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY,
};

/* Advertising chỉ chở flags (3 byte) + UUID 128-bit (18 byte) = 21/31. Tên đi
 * trong scan response, nơi còn nguyên 31 byte. */
static esp_ble_adv_data_t s_adv_data = {
    .set_scan_rsp = false,
    .include_name = false,
    .include_txpower = false,
    .min_interval = 0x0006,
    .max_interval = 0x0010,
    .appearance = 0x00,
    .manufacturer_len = 0,
    .p_manufacturer_data = NULL,
    .service_data_len = 0,
    .p_service_data = NULL,
    .service_uuid_len = sizeof(s_service_uuid),
    .p_service_uuid = (uint8_t *)s_service_uuid,
    .flag = (ESP_BLE_ADV_FLAG_GEN_DISC | ESP_BLE_ADV_FLAG_BREDR_NOT_SPT),
};

static esp_ble_adv_data_t s_scan_rsp_data = {
    .set_scan_rsp = true,
    .include_name = true,
    .include_txpower = true,
    .appearance = 0x00,
    .manufacturer_len = 0,
    .p_manufacturer_data = NULL,
    .service_data_len = 0,
    .p_service_data = NULL,
    .service_uuid_len = 0,
    .p_service_uuid = NULL,
    .flag = 0,
};

/* ---------- helpers ---------- */

static void build_device_name(char *out, size_t out_size)
{
    const char *identity = CONFIG_ACCESS_FACE_AUDIENCE_ID;
    uint8_t digest[32];
    mbedtls_sha256((const unsigned char *)identity, strlen(identity), digest, 0);
    snprintf(out, out_size, "SH-%02x%02x%02x%02x",
            digest[0], digest[1], digest[2], digest[3]);
}

static void reset_transfer_locked(void)
{
    s_in_transfer = false;
    s_reassembly_len = 0;
    s_expected_len = 0;
    s_next_seq = 0;
    memset(s_reassembly, 0, sizeof s_reassembly);
    esp_timer_stop(s_begin_timer);
}

static void begin_timeout_cb(void *argument)
{
    (void)argument;
    bool expired = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_in_transfer) {
        reset_transfer_locked();
        expired = true;
    }
    xSemaphoreGive(s_lock);
    if (expired) {
        ESP_LOGW(TAG, "transfer abandoned before COMMIT");
        face_unlock_report_transport_failure(FACE_COARSE_TIMEOUT);
    }
}

static void drop_link(void)
{
    if (s_connected && s_gatts_if != ESP_GATT_IF_NONE) {
        esp_ble_gatts_close(s_gatts_if, s_conn_id);
    }
}

/* ---------- xử lý ghi ---------- */

/* Trả về mã lỗi ATT, hoặc ESP_GATT_OK. Chạy trên core 0. Không được block. */
static esp_gatt_status_t handle_token_write(const uint8_t *value, uint16_t length)
{
    if (length < 2) {
        return ESP_GATT_INVALID_ATTR_LEN;
    }
    uint8_t opcode = value[0];
    uint8_t seq = value[1];
    const uint8_t *payload = value + 2;
    uint16_t payload_len = (uint16_t)(length - 2);

    esp_gatt_status_t status = ESP_GATT_OK;
    bool submit = false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    switch (opcode) {
    case FACE_OPCODE_BEGIN:
        if (payload_len != 2) {
            status = ESP_GATT_INVALID_ATTR_LEN;
            break;
        }
        {
            size_t declared = ((size_t)payload[0] << 8) | (size_t)payload[1];
            if (declared == 0 || declared > FACE_REASSEMBLY_MAX) {
                reset_transfer_locked();
                status = ESP_GATT_INVALID_ATTR_LEN;
                break;
            }
            reset_transfer_locked();
            s_in_transfer = true;
            s_expected_len = declared;
            s_next_seq = (uint8_t)(seq + 1u);
            esp_timer_start_once(s_begin_timer, FACE_BEGIN_TIMEOUT_US);
        }
        break;

    case FACE_OPCODE_CHUNK:
        if (!s_in_transfer || seq != s_next_seq) {
            reset_transfer_locked();
            status = ESP_GATT_WRONG_STATE;
            break;
        }
        if (payload_len == 0
                || s_reassembly_len + payload_len > s_expected_len) {
            reset_transfer_locked();
            status = ESP_GATT_INVALID_ATTR_LEN;
            break;
        }
        memcpy(s_reassembly + s_reassembly_len, payload, payload_len);
        s_reassembly_len += payload_len;
        s_next_seq = (uint8_t)(s_next_seq + 1u);
        break;

    case FACE_OPCODE_COMMIT:
        if (!s_in_transfer || seq != s_next_seq) {
            reset_transfer_locked();
            status = ESP_GATT_WRONG_STATE;
            break;
        }
        if (payload_len != 0 || s_reassembly_len != s_expected_len) {
            reset_transfer_locked();
            status = ESP_GATT_INVALID_ATTR_LEN;
            break;
        }
        s_reassembly[s_reassembly_len] = '\0';
        submit = true;
        esp_timer_stop(s_begin_timer);
        s_in_transfer = false;
        break;

    default:
        reset_transfer_locked();
        status = ESP_GATT_REQ_NOT_SUPPORTED;
        break;
    }

    size_t submit_len = s_reassembly_len;
    xSemaphoreGive(s_lock);

    if (submit) {
        if (!face_unlock_submit_token((const char *)s_reassembly, submit_len)) {
            face_gatt_publish_result(FACE_COARSE_BUSY);
        }
        xSemaphoreTake(s_lock, portMAX_DELAY);
        reset_transfer_locked();
        xSemaphoreGive(s_lock);
    }
    return status;
}

/* ---------- GATTS callback (core 0) ---------- */

static void gatts_event_handler(esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if,
                                esp_ble_gatts_cb_param_t *param)
{
    switch (event) {
    case ESP_GATTS_REG_EVT:
        s_gatts_if = gatts_if;
        {
            char name[16];
            build_device_name(name, sizeof name);
            esp_ble_gap_set_device_name(name);
            ESP_LOGI(TAG, "advertising as %s", name);
        }
        esp_ble_gap_config_adv_data(&s_adv_data);
        esp_ble_gap_config_adv_data(&s_scan_rsp_data);
        esp_ble_gatts_create_attr_tab(s_gatt_db, gatts_if, FACE_IDX_COUNT,
                FACE_SVC_INST_ID);
        break;

    case ESP_GATTS_CREAT_ATTR_TAB_EVT:
        if (param->add_attr_tab.status != ESP_GATT_OK
                || param->add_attr_tab.num_handle != FACE_IDX_COUNT) {
            ESP_LOGE(TAG, "attribute table rejected (status %d, %d handles)",
                    param->add_attr_tab.status, param->add_attr_tab.num_handle);
            break;
        }
        memcpy(s_handles, param->add_attr_tab.handles, sizeof s_handles);
        esp_ble_gatts_start_service(s_handles[FACE_IDX_SVC]);
        break;

    case ESP_GATTS_CONNECT_EVT:
        if (esp_timer_get_time() < s_lockout_until_us) {
            ESP_LOGW(TAG, "connection refused: lockout active");
            esp_ble_gatts_close(gatts_if, param->connect.conn_id);
            break;
        }
        s_conn_id = param->connect.conn_id;
        s_connected = true;
        s_mtu = 23;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        reset_transfer_locked();
        xSemaphoreGive(s_lock);
        break;

    case ESP_GATTS_MTU_EVT:
        s_mtu = param->mtu.mtu;
        ESP_LOGI(TAG, "MTU %u", (unsigned)s_mtu);
        if (s_mtu < FACE_MIN_MTU) {
            ESP_LOGW(TAG, "MTU too small; dropping link");
            drop_link();
        }
        break;

    case ESP_GATTS_DISCONNECT_EVT:
        s_connected = false;
        s_result_ccc[0] = 0;
        s_result_ccc[1] = 0;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        reset_transfer_locked();
        xSemaphoreGive(s_lock);
        esp_ble_gap_start_advertising(&s_adv_params);
        break;

    case ESP_GATTS_READ_EVT:
        if (param->read.handle == s_handles[FACE_IDX_CHALLENGE_VAL]) {
            esp_gatt_rsp_t response;
            memset(&response, 0, sizeof response);
            response.attr_value.handle = param->read.handle;
            char challenge[FACE_ASSERTION_CHALLENGE_MAX + 1];
            esp_gatt_status_t status = ESP_GATT_OK;
            if (face_unlock_issue_challenge(challenge, sizeof challenge)) {
                size_t length = strlen(challenge);
                response.attr_value.len = (uint16_t)length;
                memcpy(response.attr_value.value, challenge, length);
            } else {
                status = ESP_GATT_INTERNAL_ERROR;
            }
            esp_ble_gatts_send_response(gatts_if, param->read.conn_id,
                    param->read.trans_id, status, &response);
        }
        break;

    case ESP_GATTS_WRITE_EVT:
        if (param->write.handle != s_handles[FACE_IDX_TOKEN_VAL]) {
            break;
        }
        if (param->write.is_prep) {
            /* Long write không được hỗ trợ: chunking đã làm việc đó ở tầng
             * ứng dụng, nơi ta kiểm soát được kích thước. */
            if (param->write.need_rsp) {
                esp_ble_gatts_send_response(gatts_if, param->write.conn_id,
                        param->write.trans_id, ESP_GATT_REQ_NOT_SUPPORTED, NULL);
            }
            break;
        }
        {
            esp_gatt_status_t status =
                    handle_token_write(param->write.value, param->write.len);
            if (param->write.need_rsp) {
                esp_ble_gatts_send_response(gatts_if, param->write.conn_id,
                        param->write.trans_id, status, NULL);
            }
        }
        break;

    default:
        break;
    }
}

/* ---------- GAP callback ---------- */

static void gap_event_handler(esp_gap_ble_cb_event_t event,
                              esp_ble_gap_cb_param_t *param)
{
    (void)param;
    switch (event) {
    case ESP_GAP_BLE_ADV_DATA_SET_COMPLETE_EVT:
        s_adv_data_ready = true;
        break;
    case ESP_GAP_BLE_SCAN_RSP_DATA_SET_COMPLETE_EVT:
        s_scan_rsp_ready = true;
        break;
    default:
        return;
    }
    if (s_adv_data_ready && s_scan_rsp_ready) {
        esp_ble_gap_start_advertising(&s_adv_params);
    }
}

/* ---------- public API ---------- */

bool face_gatt_init(void)
{
    if (s_started) {
        return true;
    }
    if (!face_unlock_is_enabled()) {
        ESP_LOGW(TAG, "face unlock disabled; not starting GATT server");
        return false;
    }

    s_lock = xSemaphoreCreateMutex();
    if (s_lock == NULL) {
        return false;
    }
    const esp_timer_create_args_t timer_args = {
        .callback = begin_timeout_cb,
        .name = "face_begin",
    };
    if (esp_timer_create(&timer_args, &s_begin_timer) != ESP_OK) {
        return false;
    }

    esp_err_t err;
    if (esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_IDLE) {
        esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT);
        esp_bt_controller_config_t bt_config = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
        err = esp_bt_controller_init(&bt_config);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "controller init failed (%s)", esp_err_to_name(err));
            return false;
        }
    }
    if (esp_bt_controller_get_status() != ESP_BT_CONTROLLER_STATUS_ENABLED) {
        err = esp_bt_controller_enable(ESP_BT_MODE_BLE);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "controller enable failed (%s)", esp_err_to_name(err));
            return false;
        }
    }
    if (esp_bluedroid_get_status() == ESP_BLUEDROID_STATUS_UNINITIALIZED) {
        err = esp_bluedroid_init();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "bluedroid init failed (%s)", esp_err_to_name(err));
            return false;
        }
    }
    if (esp_bluedroid_get_status() != ESP_BLUEDROID_STATUS_ENABLED) {
        err = esp_bluedroid_enable();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "bluedroid enable failed (%s)", esp_err_to_name(err));
            return false;
        }
    }

    /* Không ESP_ERROR_CHECK trên đường face: một cửa vẫn phải đọc được thẻ và
     * vân tay khi BLE hỏng, chứ không panic rồi reboot vòng lặp. */
    err = esp_ble_gatts_register_callback(gatts_event_handler);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gatts callback register failed (%s)", esp_err_to_name(err));
        return false;
    }
    err = esp_ble_gap_register_callback(gap_event_handler);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gap callback register failed (%s)", esp_err_to_name(err));
        return false;
    }
    err = esp_ble_gatts_app_register(FACE_APP_ID);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "app register failed (%s)", esp_err_to_name(err));
        return false;
    }
    err = esp_ble_gatt_set_local_mtu(FACE_LOCAL_MTU);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "local MTU stays at default (%s)", esp_err_to_name(err));
    }

    s_started = true;
    return true;
}

void face_gatt_publish_result(face_coarse_result_t coarse)
{
    if (coarse == FACE_COARSE_GRANTED) {
        s_consecutive_failures = 0;
    } else {
        s_consecutive_failures++;
    }

    s_result_value[0] = FACE_RESULT_FRAME_VERSION;
    s_result_value[1] = (uint8_t)coarse;

    bool notify_enabled = (s_result_ccc[0] & 0x01u) != 0;
    if (s_started && s_connected && notify_enabled) {
        esp_ble_gatts_send_indicate(s_gatts_if, s_conn_id,
                s_handles[FACE_IDX_RESULT_VAL], sizeof s_result_value,
                s_result_value, false);
    }

    if (s_consecutive_failures >= CONFIG_ACCESS_FACE_FAIL_LOCKOUT_COUNT) {
        ESP_LOGW(TAG, "%u consecutive failures; blocking for 30s",
                (unsigned)s_consecutive_failures);
        s_consecutive_failures = 0;
        s_lockout_until_us = esp_timer_get_time() + FACE_LOCKOUT_US;
        drop_link();
    }
}
```

- [ ] **Step 5: Nối vào `main.c`**

Thêm include cạnh `#include "face_unlock.h"`:

```c
#include "face_gatt.h"
```

Thay thân `face_unlock_on_result` (đã tạo ở Task 8) bằng:

```c
static void face_unlock_on_result(face_coarse_result_t coarse, void *context)
{
    (void)context;
    face_gatt_publish_result(coarse);
}
```

Trong `network_supervisor_task`, đặt lời gọi `face_gatt_init()` ngay ĐẦU nhánh `if (s_provisioned)` (dòng 900), trước vòng lặp retry Wi-Fi:

```c
    if (s_provisioned) {
#ifdef CONFIG_ACCESS_FACE_UNLOCK
        /* Phải chạy trước vòng retry: khi Wi-Fi lên, task này gọi
         * vTaskDelete(NULL) ở dòng 906 và không bao giờ chạy tiếp. Đặt sau đó
         * thì face unlock chỉ khởi động khi Wi-Fi hỏng — đúng ngược. */
        if (!face_gatt_init()) {
            ESP_LOGW(TAG, "BLE face unlock did not start");
        }
#endif
```

`face_gatt_init()` tự bỏ qua nếu `face_unlock_is_enabled()` là false, nên nhánh chưa provision key vẫn chạy bình thường.

- [ ] **Step 6: Build**

```bash
cd /home/huynn/smart_home/node_rfid_finger_print
~/.platformio/penv/bin/pio run -e esp32-s3-devkitc-1
```

Expected: `SUCCESS`. Nếu linker kêu thiếu `esp_ble_gap_config_adv_data` hoặc `esp_ble_gap_start_advertising` thì Step 1 chưa có hiệu lực — xoá `sdkconfig.esp32-s3-devkitc-1` và build lại.

- [ ] **Step 7: Kiểm tra dung lượng còn lại**

```bash
cd /home/huynn/smart_home/node_rfid_finger_print
~/.platformio/penv/bin/pio run -e esp32-s3-devkitc-1 -t size 2>&1 | tail -20
```

Expected: phần `app` vừa trong partition `factory` khai báo ở `partitions.csv`. Bluedroid GATTS thêm khoảng vài chục KB flash. Nếu tràn, ghi lại con số thật và dừng lại hỏi trước khi đổi bảng phân vùng — đổi partition table là việc phải flash lại toàn bộ và làm mất NVS đã provision.

- [ ] **Step 8: Chạy lại host test**

```bash
ctest --test-dir /tmp/access-node-tests --output-on-failure
```

Expected: mọi target vẫn pass. Task này không đụng module thuần nào.

- [ ] **Step 9: Commit**

```bash
cd /home/huynn/smart_home
git add node_rfid_finger_print/include/face_gatt.h \
        node_rfid_finger_print/src/face_gatt.c \
        node_rfid_finger_print/src/main.c \
        node_rfid_finger_print/sdkconfig.defaults \
        docs/BLE_UUID_REGISTRY.md
git commit -m "feat: expose a BLE GATT peripheral for chunked Face Assertion submission"
```

---

## Task 10: Cho phép prototype profile trong `face_assertion.py`

Phía Python hiện từ chối ký bất cứ assertion nào không có PAD thật. Đó là mặc định đúng và phải giữ nguyên là mặc định. Task này thêm một cửa mở tường minh, tắt sẵn, để prototype đơn yếu tố ký được `pad_result="not_run"`.

Test hiện có ở `tests/test_face_assertion.py:156-160` khoá hành vi mặc định lại. **Không được sửa test đó.** Nếu nó đỏ nghĩa là mặc định đã bị nới lỏng — chính là điều task này phải tránh.

**Files:**
- Modify: `secure-face-access-3ddfa/src/face_access/face_assertion.py:101`, `:141-142`, `:170-190`
- Test: `secure-face-access-3ddfa/tests/test_face_assertion.py`

**Interfaces:**
- Produces:
  - `claims_from_dict(raw: object, *, maximum_ttl_seconds: int, allow_prototype_pad: bool = False) -> FaceAssertionClaims`
  - `sign_face_assertion(claims: FaceAssertionClaims, *, secret: bytes, maximum_ttl_seconds: int = 5, allow_prototype_pad: bool = False) -> str`

- [ ] **Step 1: Viết test đỏ**

Thêm vào cuối `secure-face-access-3ddfa/tests/test_face_assertion.py`:

```python
def test_prototype_profile_allows_pad_not_run_but_never_pad_failed() -> None:
    token = sign_face_assertion(
        _claims(pad_result="not_run"), secret=SECRET, allow_prototype_pad=True
    )
    assert token.startswith("fa1.")

    with pytest.raises(FaceAssertionError, match="PAD"):
        sign_face_assertion(
            _claims(pad_result="failed"), secret=SECRET, allow_prototype_pad=True
        )


def test_prototype_profile_is_opt_in_per_call() -> None:
    # Bật cho một lần ký không được rò sang lần sau.
    sign_face_assertion(
        _claims(pad_result="not_run"), secret=SECRET, allow_prototype_pad=True
    )
    with pytest.raises(FaceAssertionError, match="PAD"):
        sign_face_assertion(_claims(pad_result="not_run"), secret=SECRET)
```

- [ ] **Step 2: Chạy để thấy đỏ**

```bash
cd /home/huynn/smart_home/secure-face-access-3ddfa
python -m pytest tests/test_face_assertion.py -v
```

Expected: hai test mới FAIL với `TypeError: sign_face_assertion() got an unexpected keyword argument 'allow_prototype_pad'`. Mọi test cũ PASS.

- [ ] **Step 3: Sửa `claims_from_dict`**

Trong `secure-face-access-3ddfa/src/face_access/face_assertion.py`, đổi chữ ký ở dòng 101:

```python
def claims_from_dict(
    raw: object, *, maximum_ttl_seconds: int, allow_prototype_pad: bool = False
) -> FaceAssertionClaims:
```

Và thay hai dòng 141-142:

```python
    if pad_result != "passed":
        raise FaceAssertionError("a production PAD pass is required")
```

bằng:

```python
    if pad_result != "passed" and not (allow_prototype_pad and pad_result == "not_run"):
        # "failed" bị từ chối ở cả hai chế độ: PAD đã chạy và đã nói không.
        # Ghi đè lên một câu trả lời "không" là chuyện khác hẳn với việc
        # thừa nhận là chưa ai hỏi.
        raise FaceAssertionError("a production PAD pass is required")
```

- [ ] **Step 4: Sửa `sign_face_assertion`**

Đổi chữ ký (dòng 170):

```python
def sign_face_assertion(
    claims: FaceAssertionClaims,
    *,
    secret: bytes,
    maximum_ttl_seconds: int = 5,
    allow_prototype_pad: bool = False,
) -> str:
```

Trong thân hàm, lời gọi `claims_from_dict(...)` để tự kiểm lại claims phải chuyển cờ xuống:

```python
    claims_from_dict(
        claims.to_dict(),
        maximum_ttl_seconds=maximum_ttl_seconds,
        allow_prototype_pad=allow_prototype_pad,
    )
```

Nếu hàm gọi `claims_from_dict` dưới một tên biến khác thì giữ nguyên phần còn lại của lời gọi, chỉ thêm đối số `allow_prototype_pad=allow_prototype_pad`.

- [ ] **Step 5: Chạy lại toàn bộ test Python**

```bash
cd /home/huynn/smart_home/secure-face-access-3ddfa
python -m pytest -q
```

Expected: tất cả PASS, bao gồm `test_face_assertion_requires_production_pad_and_strong_key` vốn chứng minh mặc định vẫn nghiêm.

- [ ] **Step 6: Commit**

```bash
cd /home/huynn/smart_home
git add secure-face-access-3ddfa/src/face_access/face_assertion.py \
        secure-face-access-3ddfa/tests/test_face_assertion.py
git commit -m "feat: add an opt-in prototype profile that signs assertions without PAD"
```

---

## Task 11: `ble_protocol.py` — đóng khung, giải mã kết quả, lịch backoff

Ba hàm thuần, không I/O, không bleak. Tất cả thứ khó test của lớp BLE đều nằm ở đây để phần còn lại chỉ là ống dẫn.

**Files:**
- Create: `secure-face-access-3ddfa/src/face_access/ble_protocol.py`
- Test: `secure-face-access-3ddfa/tests/test_ble_protocol.py`

**Interfaces:**
- Produces:
  - `SERVICE_UUID`, `CHALLENGE_UUID`, `TOKEN_UUID`, `RESULT_UUID` — `str`
  - `OPCODE_BEGIN = 0x01`, `OPCODE_CHUNK = 0x02`, `OPCODE_COMMIT = 0x03`
  - `RESULT_FRAME_VERSION = 0x01`
  - `MINIMUM_MTU = 100`, `FRAME_HEADER_BYTES = 2`, `ATT_WRITE_OVERHEAD = 3`
  - `class ProtocolError(ValueError)`
  - `build_token_frames(token: bytes, *, mtu: int) -> list[bytes]`
  - `parse_result_notification(payload: bytes) -> str`
  - `reconnect_delays(rng: random.Random) -> Iterator[float]`

- [ ] **Step 1: Viết test đỏ**

Tạo `secure-face-access-3ddfa/tests/test_ble_protocol.py`:

```python
from __future__ import annotations

import itertools
import random

import pytest

from face_access.ble_protocol import (
    ATT_WRITE_OVERHEAD,
    FRAME_HEADER_BYTES,
    MINIMUM_MTU,
    OPCODE_BEGIN,
    OPCODE_CHUNK,
    OPCODE_COMMIT,
    RESULT_FRAME_VERSION,
    ProtocolError,
    build_token_frames,
    parse_result_notification,
    reconnect_delays,
)


def _reassemble(frames: list[bytes]) -> bytes:
    return b"".join(frame[FRAME_HEADER_BYTES:] for frame in frames[1:-1])


def test_frames_round_trip_a_realistic_token() -> None:
    token = b"fa1." + b"x" * 888 + b"." + b"y" * 43
    assert len(token) == 936
    frames = build_token_frames(token, mtu=247)

    assert frames[0][0] == OPCODE_BEGIN
    assert frames[-1][0] == OPCODE_COMMIT
    assert all(frame[0] == OPCODE_CHUNK for frame in frames[1:-1])
    assert _reassemble(frames) == token


def test_begin_declares_the_total_length_big_endian() -> None:
    token = b"a" * 300
    frames = build_token_frames(token, mtu=247)
    assert frames[0][2:] == (300).to_bytes(2, "big")


def test_sequence_numbers_increment_and_wrap() -> None:
    frames = build_token_frames(b"z" * 4000, mtu=MINIMUM_MTU)
    sequences = [frame[1] for frame in frames]
    expected = [n % 256 for n in range(len(frames))]
    assert sequences == expected


def test_commit_carries_no_payload() -> None:
    frames = build_token_frames(b"abc", mtu=247)
    assert len(frames[-1]) == FRAME_HEADER_BYTES


def test_no_frame_exceeds_the_att_write_budget() -> None:
    for mtu in (MINIMUM_MTU, 185, 247, 517):
        frames = build_token_frames(b"q" * 936, mtu=mtu)
        assert max(len(frame) for frame in frames) <= mtu - ATT_WRITE_OVERHEAD


def test_small_mtu_and_empty_token_are_refused() -> None:
    with pytest.raises(ProtocolError, match="MTU"):
        build_token_frames(b"abc", mtu=MINIMUM_MTU - 1)
    with pytest.raises(ProtocolError, match="empty"):
        build_token_frames(b"", mtu=247)


def test_token_larger_than_the_length_field_is_refused() -> None:
    with pytest.raises(ProtocolError, match="too large"):
        build_token_frames(b"w" * 65536, mtu=247)


def test_result_notification_decodes_every_coarse_code() -> None:
    names = [
        "granted",
        "denied",
        "timeout",
        "too_large",
        "busy",
        "unavailable",
        "error",
    ]
    for code, name in enumerate(names):
        assert parse_result_notification(bytes([RESULT_FRAME_VERSION, code])) == name


def test_malformed_result_notifications_are_refused() -> None:
    with pytest.raises(ProtocolError):
        parse_result_notification(b"\x01")
    with pytest.raises(ProtocolError):
        parse_result_notification(b"\x02\x00")
    with pytest.raises(ProtocolError):
        parse_result_notification(bytes([RESULT_FRAME_VERSION, 99]))


def test_backoff_grows_then_caps_and_stays_jittered() -> None:
    delays = list(itertools.islice(reconnect_delays(random.Random(7)), 8))
    assert all(0.8 <= delays[0] <= 1.2)
    assert all(delays[i] < delays[i + 1] for i in range(3))
    assert all(delay <= 36.0 for delay in delays)
    assert delays[-1] >= 24.0

    # Cùng seed, cùng dãy: lịch này phải kiểm chứng được.
    assert list(itertools.islice(reconnect_delays(random.Random(7)), 8)) == delays
```

- [ ] **Step 2: Chạy để thấy đỏ**

```bash
cd /home/huynn/smart_home/secure-face-access-3ddfa
python -m pytest tests/test_ble_protocol.py -q
```

Expected: collection error `ModuleNotFoundError: No module named 'face_access.ble_protocol'`.

- [ ] **Step 3: Viết module**

Tạo `secure-face-access-3ddfa/src/face_access/ble_protocol.py`:

```python
"""Đóng khung cho Face Assertion trên GATT.

Không có bleak ở đây. Mọi quyết định phụ thuộc kích thước hay thứ tự đều là
hàm thuần, nên chúng test được mà không cần một chiếc radio nào.

Xem docs/BLE_UUID_REGISTRY.md để biết vì sao bốn UUID này lại có dạng như vậy.
"""

from __future__ import annotations

from collections.abc import Iterator
import random

SERVICE_UUID = "00000001-5348-4453-9a1e-3f7c6b204d81"
CHALLENGE_UUID = "00000002-5348-4453-9a1e-3f7c6b204d81"
TOKEN_UUID = "00000003-5348-4453-9a1e-3f7c6b204d81"
RESULT_UUID = "00000004-5348-4453-9a1e-3f7c6b204d81"

OPCODE_BEGIN = 0x01
OPCODE_CHUNK = 0x02
OPCODE_COMMIT = 0x03

RESULT_FRAME_VERSION = 0x01

# [opcode][seq]
FRAME_HEADER_BYTES = 2
# ATT Write Request tiêu 3 byte của MTU cho opcode và handle.
ATT_WRITE_OVERHEAD = 3
# Khớp với FACE_MIN_MTU phía firmware.
MINIMUM_MTU = 100
# Trường độ dài trong khung BEGIN rộng 2 byte.
MAXIMUM_TOKEN_BYTES = 0xFFFF

_FIRST_DELAY_SECONDS = 1.0
_MAXIMUM_DELAY_SECONDS = 30.0
_JITTER = 0.2

_COARSE_NAMES = (
    "granted",
    "denied",
    "timeout",
    "too_large",
    "busy",
    "unavailable",
    "error",
)


class ProtocolError(ValueError):
    """Khung sai hoặc tham số không dùng được."""


def build_token_frames(token: bytes, *, mtu: int) -> list[bytes]:
    """Cắt một token thành BEGIN, nhiều CHUNK, rồi COMMIT.

    Số thứ tự bắt đầu từ 0 ở BEGIN và tăng một đơn vị mỗi khung, quay vòng theo
    modulo 256. Firmware từ chối bất kỳ khung nào lệch thứ tự, nên một chunk bị
    mất sẽ dừng cả lượt thay vì ráp ra một token khác.
    """
    if mtu < MINIMUM_MTU:
        raise ProtocolError(f"MTU {mtu} is below the {MINIMUM_MTU} byte minimum")
    if not token:
        raise ProtocolError("refusing to frame an empty token")
    if len(token) > MAXIMUM_TOKEN_BYTES:
        raise ProtocolError(f"token of {len(token)} bytes is too large to frame")

    capacity = mtu - ATT_WRITE_OVERHEAD - FRAME_HEADER_BYTES
    sequence = 0
    frames = [
        bytes([OPCODE_BEGIN, sequence]) + len(token).to_bytes(2, "big"),
    ]
    for offset in range(0, len(token), capacity):
        sequence = (sequence + 1) % 256
        frames.append(
            bytes([OPCODE_CHUNK, sequence]) + token[offset : offset + capacity]
        )
    sequence = (sequence + 1) % 256
    frames.append(bytes([OPCODE_COMMIT, sequence]))
    return frames


def parse_result_notification(payload: bytes) -> str:
    """Đổi hai byte notify thành tên mã thô."""
    if len(payload) != 2:
        raise ProtocolError(f"result frame must be 2 bytes, got {len(payload)}")
    if payload[0] != RESULT_FRAME_VERSION:
        raise ProtocolError(f"unknown result frame version {payload[0]}")
    if payload[1] >= len(_COARSE_NAMES):
        raise ProtocolError(f"unknown coarse result {payload[1]}")
    return _COARSE_NAMES[payload[1]]


def reconnect_delays(rng: random.Random) -> Iterator[float]:
    """Sinh vô hạn: 1, 2, 4, 8, 16, 30, 30, ... giây, mỗi giá trị ±20%.

    Jitter tránh việc nhiều laptop cùng đập vào node một nhịp sau khi node
    reboot. Nhận sẵn một Random để lịch này kiểm chứng được.
    """
    delay = _FIRST_DELAY_SECONDS
    while True:
        yield delay * (1.0 + rng.uniform(-_JITTER, _JITTER))
        delay = min(delay * 2.0, _MAXIMUM_DELAY_SECONDS)
```

- [ ] **Step 4: Chạy để thấy xanh**

```bash
cd /home/huynn/smart_home/secure-face-access-3ddfa
python -m pytest tests/test_ble_protocol.py -q
```

Expected: 10 passed.

- [ ] **Step 5: Kiểm tra coverage của module này**

```bash
cd /home/huynn/smart_home/secure-face-access-3ddfa
python -m pytest tests/test_ble_protocol.py --cov=src/face_access/ble_protocol --cov-report=term-missing -q
```

Expected: coverage 100% cho `ble_protocol.py` (mọi nhánh raise đều có test). Nếu `pytest-cov` chưa cài thì bỏ qua bước này và ghi lại là đã bỏ qua.

- [ ] **Step 6: Commit**

```bash
cd /home/huynn/smart_home
git add secure-face-access-3ddfa/src/face_access/ble_protocol.py \
        secure-face-access-3ddfa/tests/test_ble_protocol.py
git commit -m "feat: add BLE framing, result decoding and reconnect backoff"
```

---

## Task 12: `door.py` — interface cửa và bản không làm gì

Pipeline không được biết BLE là gì. Nó biết có một `DoorController`. Nhờ vậy pipeline test được mà không cần radio, và Phase 2 (AOSP) chỉ cần thay một implementation.

Mặc định là `NullDoorController`: nếu ai đó quên nối dây, cửa không mở — chứ không phải mở.

**Files:**
- Create: `secure-face-access-3ddfa/src/face_access/door.py`
- Test: `secure-face-access-3ddfa/tests/test_door.py`

**Interfaces:**
- Produces:
  - `class DoorStatus(str, Enum)` — `GRANTED, DENIED, TIMEOUT, TOO_LARGE, BUSY, UNAVAILABLE, ERROR, NOT_ATTEMPTED`
  - `@dataclass(frozen=True, slots=True) class UnlockRequest` — `subject_id: str`, `score_ppm: int`, `camera_id: str`, `requested_at: datetime`
  - `class DoorController(Protocol)` — `request_unlock(self, request: UnlockRequest) -> DoorStatus`, `close(self) -> None`
  - `class NullDoorController` — cài đặt Protocol trên
  - `status_from_coarse_name(name: str) -> DoorStatus`

- [ ] **Step 1: Viết test đỏ**

Tạo `secure-face-access-3ddfa/tests/test_door.py`:

```python
from __future__ import annotations

from datetime import datetime, timezone

import pytest

from face_access.ble_protocol import ProtocolError
from face_access.door import (
    DoorController,
    DoorStatus,
    NullDoorController,
    UnlockRequest,
    status_from_coarse_name,
)


def _request() -> UnlockRequest:
    return UnlockRequest(
        subject_id="person-123",
        score_ppm=812345,
        camera_id="laptop-webcam",
        requested_at=datetime(2026, 8, 9, 12, 0, 0, tzinfo=timezone.utc),
    )


def test_null_controller_never_reports_a_grant() -> None:
    controller = NullDoorController()
    assert controller.request_unlock(_request()) is DoorStatus.NOT_ATTEMPTED
    controller.close()


def test_null_controller_satisfies_the_protocol() -> None:
    controller: DoorController = NullDoorController()
    assert isinstance(controller.request_unlock(_request()), DoorStatus)


def test_unlock_request_is_immutable() -> None:
    request = _request()
    with pytest.raises(AttributeError):
        request.subject_id = "someone-else"  # type: ignore[misc]


def test_every_coarse_name_maps_to_a_status() -> None:
    pairs = {
        "granted": DoorStatus.GRANTED,
        "denied": DoorStatus.DENIED,
        "timeout": DoorStatus.TIMEOUT,
        "too_large": DoorStatus.TOO_LARGE,
        "busy": DoorStatus.BUSY,
        "unavailable": DoorStatus.UNAVAILABLE,
        "error": DoorStatus.ERROR,
    }
    for name, status in pairs.items():
        assert status_from_coarse_name(name) is status


def test_unknown_coarse_name_is_refused_rather_than_guessed() -> None:
    with pytest.raises(ProtocolError):
        status_from_coarse_name("opened_probably")
```

- [ ] **Step 2: Chạy để thấy đỏ**

```bash
cd /home/huynn/smart_home/secure-face-access-3ddfa
python -m pytest tests/test_door.py -q
```

Expected: `ModuleNotFoundError: No module named 'face_access.door'`.

- [ ] **Step 3: Viết module**

Tạo `secure-face-access-3ddfa/src/face_access/door.py`:

```python
"""Ranh giới giữa pipeline nhận diện và bộ điều khiển cửa.

Pipeline không biết BLE. Nó biết có một DoorController và một DoorStatus.
Phase 2 thay BleDoorController bằng một implementation dùng BluetoothGatt
của Android mà không phải sửa pipeline.
"""

from __future__ import annotations

from dataclasses import dataclass
from datetime import datetime
from enum import Enum
from typing import Protocol

from .ble_protocol import ProtocolError


class DoorStatus(str, Enum):
    """Kết quả một lần xin mở cửa, nhìn từ phía laptop."""

    GRANTED = "granted"
    DENIED = "denied"
    TIMEOUT = "timeout"
    TOO_LARGE = "too_large"
    BUSY = "busy"
    UNAVAILABLE = "unavailable"
    ERROR = "error"
    # Không có controller nào được nối, hoặc controller từ chối thử.
    NOT_ATTEMPTED = "not_attempted"


@dataclass(frozen=True, slots=True)
class UnlockRequest:
    """Một yếu tố đã được nhận diện, chưa phải một lệnh mở cửa.

    Node mới là bên quyết định. Object này chỉ chở đủ dữ liệu để ký thành một
    Face Assertion.
    """

    subject_id: str
    score_ppm: int
    camera_id: str
    requested_at: datetime


class DoorController(Protocol):
    def request_unlock(self, request: UnlockRequest) -> DoorStatus:
        """Chặn cho tới khi node trả lời hoặc hết hạn. Không bao giờ raise."""
        ...

    def close(self) -> None:
        """Nhả mọi tài nguyên. Gọi nhiều lần vẫn an toàn."""
        ...


class NullDoorController:
    """Mặc định khi chưa cấu hình controller nào.

    Trả NOT_ATTEMPTED chứ không phải GRANTED: một sợi dây quên nối phải làm
    cửa đóng, không phải làm cửa mở.
    """

    def request_unlock(self, request: UnlockRequest) -> DoorStatus:
        del request
        return DoorStatus.NOT_ATTEMPTED

    def close(self) -> None:
        return None


def status_from_coarse_name(name: str) -> DoorStatus:
    """Đổi tên mã thô từ ble_protocol thành DoorStatus.

    Tên lạ là lỗi chứ không phải một mặc định. Một node lạ trả về mã lạ không
    được âm thầm biến thành GRANTED.
    """
    try:
        return DoorStatus(name)
    except ValueError as error:
        raise ProtocolError(f"unknown coarse result name {name!r}") from error
```

- [ ] **Step 4: Chạy để thấy xanh**

```bash
cd /home/huynn/smart_home/secure-face-access-3ddfa
python -m pytest tests/test_door.py -q
```

Expected: 5 passed.

- [ ] **Step 5: Commit**

```bash
cd /home/huynn/smart_home
git add secure-face-access-3ddfa/src/face_access/door.py \
        secure-face-access-3ddfa/tests/test_door.py
git commit -m "feat: add the door controller interface and a fail-closed null implementation"
```

---

## Task 13: Cấu hình `controller_link` và cờ prototype

**Một cái bẫy phải để ý.** Lời gọi `AppConfig(...)` ở `config.py:249-251` truyền **theo vị trí**:

```python
    return AppConfig(
        camera, three_ddfa, recognition, security, database, authorization, project_root=base
    )
```

Thêm một field vào `AppConfig` trước `project_root` mà không sửa lời gọi này thì `authorization` sẽ rơi vào chỗ của field mới, và Python sẽ không báo lỗi kiểu nào cả — nó chỉ chạy sai. Step 4 sửa lời gọi.

**Files:**
- Modify: `secure-face-access-3ddfa/src/face_access/config.py`
- Modify: `secure-face-access-3ddfa/config.example.yaml:53-59`
- Modify: `secure-face-access-3ddfa/pyproject.toml`
- Test: `secure-face-access-3ddfa/tests/test_config.py`

**Interfaces:**
- Produces:
  - `@dataclass(frozen=True, slots=True) class ControllerLinkConfig` — `enabled: bool`, `address: str | None`, `device_name: str | None`, `hmac_key_file: Path | None`, `issuer_id: str`, `audience_controller_id: str`, `key_id: str`, `assertion_ttl_seconds: int`, `connect_timeout_seconds: float`, `unlock_timeout_seconds: float`, `unlock_cooldown_seconds: int`
  - `AuthorizationConfig.prototype_profile: bool = False`
  - `AppConfig.controller_link: ControllerLinkConfig`

- [ ] **Step 1: Viết test đỏ**

Thêm vào `secure-face-access-3ddfa/tests/test_config.py` (nếu file chưa tồn tại thì tạo mới với cùng nội dung, thêm `from __future__ import annotations`, `from pathlib import Path`, `import pytest`, `import yaml`, `from face_access.config import load_config`):

```python
def _write_config(tmp_path: Path, controller: dict[str, object],
                  authorization: dict[str, object] | None = None) -> Path:
    document = {
        "camera": {"source": "0"},
        "three_ddfa": {"root": "third_party/3DDFA_V2"},
        "recognition": {"model_path": "models/face_recognition_sface_2021dec.onnx"},
        "security": {"master_key_file": "secrets/master_key.b64"},
        "database": {"url": "sqlite:///data/face_access.db"},
        "authorization": authorization or {},
        "controller_link": controller,
    }
    path = tmp_path / "config.yaml"
    path.write_text(yaml.safe_dump(document), encoding="utf-8")
    return path


def _key_file(tmp_path: Path) -> Path:
    path = tmp_path / "controller.b64"
    path.write_text("A" * 43 + "=\n", encoding="utf-8")
    path.chmod(0o600)
    return path


def test_controller_link_defaults_to_disabled(tmp_path: Path) -> None:
    config = load_config(_write_config(tmp_path, {}))
    assert config.controller_link.enabled is False
    assert config.controller_link.hmac_key_file is None
    assert config.authorization.prototype_profile is False


def test_enabling_the_link_requires_face_assertion_enabled(tmp_path: Path) -> None:
    path = _write_config(
        tmp_path,
        {"enabled": True, "device_name": "SH-deadbeef",
         "hmac_key_file": str(_key_file(tmp_path))},
    )
    with pytest.raises(ValueError, match="face_assertion_enabled"):
        load_config(path)


def test_enabling_the_link_requires_an_address_or_a_name(tmp_path: Path) -> None:
    path = _write_config(
        tmp_path,
        {"enabled": True, "hmac_key_file": str(_key_file(tmp_path))},
        {"face_assertion_enabled": True},
    )
    with pytest.raises(ValueError, match="address or device_name"):
        load_config(path)


def test_enabling_the_link_requires_a_key_file_that_exists(tmp_path: Path) -> None:
    path = _write_config(
        tmp_path,
        {"enabled": True, "device_name": "SH-deadbeef",
         "hmac_key_file": str(tmp_path / "absent.b64")},
        {"face_assertion_enabled": True},
    )
    with pytest.raises(ValueError, match="hmac_key_file"):
        load_config(path)


def test_group_readable_key_file_is_refused(tmp_path: Path) -> None:
    key = _key_file(tmp_path)
    key.chmod(0o644)
    path = _write_config(
        tmp_path,
        {"enabled": True, "device_name": "SH-deadbeef", "hmac_key_file": str(key)},
        {"face_assertion_enabled": True},
    )
    with pytest.raises(ValueError, match="permission"):
        load_config(path)


def test_ttl_above_the_protocol_ceiling_is_refused(tmp_path: Path) -> None:
    path = _write_config(
        tmp_path,
        {"enabled": True, "device_name": "SH-deadbeef",
         "hmac_key_file": str(_key_file(tmp_path)), "assertion_ttl_seconds": 6},
        {"face_assertion_enabled": True},
    )
    with pytest.raises(ValueError, match="assertion_ttl_seconds"):
        load_config(path)


def test_prototype_profile_contradicting_require_pad_is_refused(tmp_path: Path) -> None:
    path = _write_config(
        tmp_path,
        {},
        {"prototype_profile": True, "require_pad_for_assertion": True},
    )
    with pytest.raises(ValueError, match="prototype_profile"):
        load_config(path)
```

Các test bật `face_assertion_enabled` sẽ vấp thêm vào kiểm tra `threshold_calibrated` đã có sẵn ở dòng 244-248. Đó là hành vi đúng và các test trên vẫn đỏ/xanh theo đúng thông điệp riêng của chúng vì mọi kiểm tra `controller_link` được đặt **trước** kiểm tra đó (Step 4).

- [ ] **Step 2: Chạy để thấy đỏ**

```bash
cd /home/huynn/smart_home/secure-face-access-3ddfa
python -m pytest tests/test_config.py -q
```

Expected: các test mới FAIL với `AttributeError: 'AppConfig' object has no attribute 'controller_link'`.

- [ ] **Step 3: Thêm dataclass**

Trong `secure-face-access-3ddfa/src/face_access/config.py`, thêm sau `AuthorizationConfig` (sau dòng 77):

```python
@dataclass(frozen=True, slots=True)
class ControllerLinkConfig:
    """Đường BLE tới bộ điều khiển cửa ESP32.

    Bật cái này không mở cửa. Nó chỉ cho phép laptop gửi một yếu tố đã ký; node
    vẫn giữ toàn quyền quyết định.
    """

    enabled: bool = False
    address: str | None = None
    device_name: str | None = None
    hmac_key_file: Path | None = None
    issuer_id: str = "face-node-laptop"
    audience_controller_id: str = "door_node_1"
    key_id: str = "face-key-1"
    # Trần của protocol là 5. Ký ở 4 để còn chỗ cho một chặng BLE chậm.
    assertion_ttl_seconds: int = 4
    connect_timeout_seconds: float = 10.0
    unlock_timeout_seconds: float = 8.0
    unlock_cooldown_seconds: int = 10
```

Thêm field vào `AuthorizationConfig`:

```python
@dataclass(frozen=True, slots=True)
class AuthorizationConfig:
    attendance_cooldown_seconds: int = 60
    face_assertion_enabled: bool = False
    require_pad_for_assertion: bool = True
    # Ký được assertion có pad_result="not_run". Chỉ dùng cho prototype bàn thí nghiệm.
    prototype_profile: bool = False
```

Thêm field vào `AppConfig`, **trước** `project_root`:

```python
@dataclass(frozen=True, slots=True)
class AppConfig:
    camera: CameraConfig
    three_ddfa: ThreeDdfaConfig
    recognition: RecognitionConfig
    security: SecurityConfig
    database: DatabaseConfig
    authorization: AuthorizationConfig
    # Có default để tests/test_pipeline_security.py:68-94 — nơi dựng AppConfig
    # bằng tay và không quan tâm tới BLE — vẫn dựng được. Một dataclass frozen
    # là hashable nên dùng làm default value hợp lệ.
    controller_link: ControllerLinkConfig = ControllerLinkConfig()
    # Directory the config file lives in. Checksum manifest entries are relative to it.
    project_root: Path = Path(".")
```

- [ ] **Step 4: Parse và validate**

Trong `load_config`, thêm vào nhóm `_mapping(...)` (sau dòng 122):

```python
    controller_raw = _mapping(raw, "controller_link")
```

Thêm `prototype_profile` vào lời dựng `AuthorizationConfig` (dòng 237-243):

```python
    authorization = AuthorizationConfig(
        attendance_cooldown_seconds=int(authorization_raw.get("attendance_cooldown_seconds", 60)),
        face_assertion_enabled=_boolean(authorization_raw, "face_assertion_enabled", False),
        require_pad_for_assertion=_boolean(
            authorization_raw, "require_pad_for_assertion", True
        ),
        prototype_profile=_boolean(authorization_raw, "prototype_profile", False),
    )
    if authorization.prototype_profile and authorization.require_pad_for_assertion:
        raise ValueError(
            "prototype_profile signs assertions without PAD, so it contradicts "
            "require_pad_for_assertion; set require_pad_for_assertion to false "
            "and accept that a photo can open this door"
        )
```

Ngay sau khối đó, và **trước** kiểm tra `face_assertion_enabled and not threshold_calibrated` ở dòng 244, chèn:

```python
    controller_key_value = controller_raw.get("hmac_key_file")
    controller_link = ControllerLinkConfig(
        enabled=_boolean(controller_raw, "enabled", False),
        address=(
            str(controller_raw["address"]) if controller_raw.get("address") else None
        ),
        device_name=(
            str(controller_raw["device_name"])
            if controller_raw.get("device_name")
            else None
        ),
        hmac_key_file=(
            _resolve(base, str(controller_key_value))
            if controller_key_value is not None
            else None
        ),
        issuer_id=str(controller_raw.get("issuer_id", "face-node-laptop")),
        audience_controller_id=str(
            controller_raw.get("audience_controller_id", "door_node_1")
        ),
        key_id=str(controller_raw.get("key_id", "face-key-1")),
        assertion_ttl_seconds=int(controller_raw.get("assertion_ttl_seconds", 4)),
        connect_timeout_seconds=float(
            controller_raw.get("connect_timeout_seconds", 10.0)
        ),
        unlock_timeout_seconds=float(controller_raw.get("unlock_timeout_seconds", 8.0)),
        unlock_cooldown_seconds=int(controller_raw.get("unlock_cooldown_seconds", 10)),
    )
    if not (1 <= controller_link.assertion_ttl_seconds <= 5):
        raise ValueError("assertion_ttl_seconds must be in [1, 5]")
    if controller_link.unlock_cooldown_seconds < 0:
        raise ValueError("unlock_cooldown_seconds must be non-negative")
    if controller_link.enabled:
        if not authorization.face_assertion_enabled:
            raise ValueError(
                "controller_link.enabled requires face_assertion_enabled"
            )
        if controller_link.address is None and controller_link.device_name is None:
            raise ValueError(
                "controller_link.enabled requires an address or device_name"
            )
        if controller_link.hmac_key_file is None:
            raise ValueError("controller_link.enabled requires hmac_key_file")
        if not controller_link.hmac_key_file.is_file():
            raise ValueError(
                f"controller_link.hmac_key_file not found: "
                f"{controller_link.hmac_key_file}"
            )
        if security.require_private_key_permissions:
            mode = controller_link.hmac_key_file.stat().st_mode
            if mode & 0o077:
                raise ValueError(
                    "controller_link.hmac_key_file has group or world permission "
                    "bits set; run chmod 600 on it"
                )
```

Sửa lời gọi trả về ở cuối hàm (dòng 249-251) để field mới không đẩy lệch các tham số vị trí:

```python
    return AppConfig(
        camera=camera,
        three_ddfa=three_ddfa,
        recognition=recognition,
        security=security,
        database=database,
        authorization=authorization,
        controller_link=controller_link,
        project_root=base,
    )
```

Đổi hẳn sang truyền theo tên: lần sau thêm field, không ai bị lệch nữa.

- [ ] **Step 5: Cập nhật config mẫu**

Thay khối `authorization` ở `secure-face-access-3ddfa/config.example.yaml:53-59` bằng:

```yaml
authorization:
  attendance_cooldown_seconds: 60
  # This never opens a relay. It only permits a signed factor for the ESP32 controller.
  face_assertion_enabled: false
  # Pose challenge is not production PAD. Keep this true unless you are running the
  # single-factor bench prototype below, which knowingly ships without PAD.
  require_pad_for_assertion: true
  # PROTOTYPE ONLY. Signs assertions with pad_result="not_run", so a printed photo
  # or a phone screen can open the door. Requires require_pad_for_assertion: false.
  # Turning this on is a decision to run an insecure door, not a convenience setting.
  prototype_profile: false

controller_link:
  # Send the signed factor to an ESP32 door controller over BLE.
  enabled: false
  # Either is enough. device_name is the SH-<8 hex> the node advertises.
  address: null
  device_name: null
  # 32 random bytes, base64. Same value as access_auth/face_hmac_key in the node's NVS.
  # chmod 600. Never commit it.
  hmac_key_file: secrets/controller_link.b64
  issuer_id: face-node-laptop
  # Must equal the node's node_id and its CONFIG_ACCESS_FACE_AUDIENCE_ID.
  audience_controller_id: door_node_1
  key_id: face-key-1
  # Protocol ceiling is 5. Four leaves room for a slow BLE hop.
  assertion_ttl_seconds: 4
  connect_timeout_seconds: 10.0
  unlock_timeout_seconds: 8.0
  # A recognized face will not ask the door again inside this window.
  unlock_cooldown_seconds: 10
```

- [ ] **Step 6: Thêm dependency**

Trong `secure-face-access-3ddfa/pyproject.toml`, thêm vào mảng `dependencies` (giữ nguyên phong cách ghim `==` của các dòng khác):

```toml
    "bleak==3.0.2",
```

Xác nhận phiên bản đang cài khớp:

```bash
cd /home/huynn/smart_home/secure-face-access-3ddfa
python -c "import bleak; print(bleak.__version__)"
```

Expected: `3.0.2`

- [ ] **Step 7: Chạy toàn bộ test Python**

```bash
cd /home/huynn/smart_home/secure-face-access-3ddfa
python -m pytest -q
```

Expected: tất cả PASS.

- [ ] **Step 8: Commit**

```bash
cd /home/huynn/smart_home
git add secure-face-access-3ddfa/src/face_access/config.py \
        secure-face-access-3ddfa/tests/test_config.py \
        secure-face-access-3ddfa/config.example.yaml \
        secure-face-access-3ddfa/pyproject.toml
git commit -m "feat: configure the BLE controller link and the prototype signing profile"
```

---

## Task 14: `ble_controller.py` — central BLE thường trực

Đây là chỗ duy nhất trong dự án chạm vào `bleak`. Bốn quy tắc của nó:

1. **Không bao giờ raise ra ngoài.** Pipeline nhận diện không được chết vì một cái dongle BLE bị rút.
2. **Không bao giờ thử lại một lần mở cửa.** Gửi lại token thứ hai sau khi lần đầu im lặng là cách tạo ra hai lần mở cửa cho một khuôn mặt. Mất kết nối giữa chừng thì trả về một trạng thái, hết.
3. **Mất kết nối là đóng, không phải mở.** Mọi nhánh lỗi trả `UNAVAILABLE`, `TIMEOUT` hoặc `ERROR`.
4. **Ký sau khi đọc challenge.** `issued_at` phải sát thời điểm gửi, vì TTL chỉ 4 giây.

**Files:**
- Create: `secure-face-access-3ddfa/src/face_access/ble_controller.py`
- Test: `secure-face-access-3ddfa/tests/test_ble_controller.py`

**Interfaces:**
- Consumes: `ControllerLinkConfig`, `AppConfig`, `UnlockRequest`, `DoorStatus`, `status_from_coarse_name`, `build_token_frames`, `parse_result_notification`, `reconnect_delays`, `FaceAssertionClaims`, `sign_face_assertion`, `file_sha256`.
- Produces:
  - `class BleDoorController` — `__init__(self, *, link, secret, allow_prototype_pad, model_name, model_version, model_sha256, calibration_id)`, `request_unlock`, `close`
  - `def load_link_secret(path: Path) -> bytes`
  - `def build_ble_door_controller(config: AppConfig) -> BleDoorController`

- [ ] **Step 1: Viết test đỏ cho phần không cần radio**

Tạo `secure-face-access-3ddfa/tests/test_ble_controller.py`:

```python
from __future__ import annotations

import base64
from datetime import datetime, timezone
from pathlib import Path

import pytest

from face_access.ble_controller import BleDoorController, load_link_secret
from face_access.config import ControllerLinkConfig
from face_access.door import DoorStatus, UnlockRequest
from face_access.face_assertion import verify_face_assertion

SECRET = b"0123456789abcdef0123456789abcdef"
MODEL_SHA256 = "a" * 64
CALIBRATION_ID = "4f22c2f6-d36a-4c38-9bcf-8d06e12a8292"


def _link(**overrides: object) -> ControllerLinkConfig:
    values: dict[str, object] = {
        "enabled": True,
        "device_name": "SH-deadbeef",
        "hmac_key_file": Path("/dev/null"),
    }
    values.update(overrides)
    return ControllerLinkConfig(**values)  # type: ignore[arg-type]


def _controller(**overrides: object) -> BleDoorController:
    return BleDoorController(
        link=_link(**overrides),
        secret=SECRET,
        allow_prototype_pad=True,
        model_name="sface",
        model_version="2021dec",
        model_sha256=MODEL_SHA256,
        calibration_id=CALIBRATION_ID,
    )


def _request() -> UnlockRequest:
    return UnlockRequest(
        subject_id="person-123",
        score_ppm=812345,
        camera_id="laptop-webcam",
        requested_at=datetime(2026, 8, 9, 12, 0, 0, tzinfo=timezone.utc),
    )


def test_load_link_secret_requires_32_bytes(tmp_path: Path) -> None:
    good = tmp_path / "good.b64"
    good.write_text(base64.b64encode(SECRET).decode("ascii") + "\n", encoding="utf-8")
    assert load_link_secret(good) == SECRET

    short = tmp_path / "short.b64"
    short.write_text(base64.b64encode(b"tooshort").decode("ascii"), encoding="utf-8")
    with pytest.raises(ValueError, match="32 bytes"):
        load_link_secret(short)


def test_signed_token_verifies_against_the_shared_secret() -> None:
    controller = _controller()
    challenge = "AQIDBAUGBwgJCgsMDQ4PEA"
    token = controller._sign(_request(), challenge, issued_at=1_800_000_000)
    claims = verify_face_assertion(
        token,
        secret=SECRET,
        expected_issuer_id="face-node-laptop",
        expected_audience_controller_id="door_node_1",
        expected_challenge_id=challenge,
        now_epoch=1_800_000_000,
        allow_prototype_pad=True,
    )
    assert claims.subject_id == "person-123"
    assert claims.score_ppm == 812345
    assert claims.expires_at_epoch == 1_800_000_004
    controller.close()


def test_ttl_from_config_is_honoured() -> None:
    controller = _controller(assertion_ttl_seconds=2)
    token = controller._sign(_request(), "AQIDBAUGBwgJCgsMDQ4PEA", issued_at=1_000_000)
    claims = verify_face_assertion(
        token,
        secret=SECRET,
        expected_issuer_id="face-node-laptop",
        expected_audience_controller_id="door_node_1",
        expected_challenge_id="AQIDBAUGBwgJCgsMDQ4PEA",
        now_epoch=1_000_000,
        allow_prototype_pad=True,
    )
    assert claims.expires_at_epoch - claims.issued_at_epoch == 2
    controller.close()


def test_cooldown_refuses_a_second_request_inside_the_window() -> None:
    controller = _controller(unlock_cooldown_seconds=10)
    controller._mark_attempt(now_monotonic=100.0)
    assert controller._cooldown_active(now_monotonic=105.0) is True
    assert controller._cooldown_active(now_monotonic=111.0) is False
    controller.close()


def test_request_unlock_without_an_adapter_reports_unavailable() -> None:
    # Không có node nào tồn tại. Phải trả về một trạng thái, không được ném lỗi.
    controller = _controller(
        device_name="SH-000000ff", connect_timeout_seconds=1.0,
        unlock_timeout_seconds=1.0,
    )
    status = controller.request_unlock(_request())
    assert status in {DoorStatus.UNAVAILABLE, DoorStatus.ERROR}
    controller.close()
```

Test cuối chạy thật với `bleak` và không mock nó. Nếu máy không có adapter BLE, nó vẫn phải xanh — đó chính là điều đang được kiểm: đường lỗi trả trạng thái chứ không ném lỗi.

`verify_face_assertion` là hàm xác minh phía Python đã có sẵn trong `face_assertion.py`. Nếu chữ ký thật của nó khác với ở trên, chạy `python -c "import inspect, face_access.face_assertion as m; print(inspect.signature(m.verify_face_assertion))"` và chỉnh lời gọi trong test cho khớp — giữ nguyên các giá trị được truyền.

- [ ] **Step 2: Chạy để thấy đỏ**

```bash
cd /home/huynn/smart_home/secure-face-access-3ddfa
python -m pytest tests/test_ble_controller.py -q
```

Expected: `ModuleNotFoundError: No module named 'face_access.ble_controller'`.

- [ ] **Step 3: Viết module**

Tạo `secure-face-access-3ddfa/src/face_access/ble_controller.py`:

```python
"""Central BLE gửi một Face Assertion đã ký tới bộ điều khiển cửa ESP32.

bleak là thư viện asyncio, còn pipeline nhận diện là vòng lặp đồng bộ trên
luồng chính. Module này giữ một event loop riêng trên một daemon thread và
bắc cầu qua run_coroutine_threadsafe.

Không có hàm nào ở đây được phép ném lỗi ra ngoài: một chiếc dongle BLE bị rút
không được làm sập hệ thống điểm danh.
"""

from __future__ import annotations

import asyncio
import base64
import binascii
import logging
from pathlib import Path
import random
import threading
import time
import uuid

from bleak import BleakClient, BleakScanner
from bleak.exc import BleakError

from .ble_protocol import (
    CHALLENGE_UUID,
    MINIMUM_MTU,
    RESULT_UUID,
    TOKEN_UUID,
    ProtocolError,
    build_token_frames,
    parse_result_notification,
    reconnect_delays,
)
from .calibration import IDENTITY_AGGREGATION, file_sha256
from .config import AppConfig, ControllerLinkConfig
from .door import DoorStatus, UnlockRequest, status_from_coarse_name
from .face_assertion import FaceAssertionClaims, sign_face_assertion

LOGGER = logging.getLogger(__name__)

SECRET_BYTES = 32
_PAD_PROVIDER_PROTOTYPE = "pose_challenge"
_PAD_VERSION_PROTOTYPE = "prototype"
_PAD_RESULT_PROTOTYPE = "not_run"


def load_link_secret(path: Path) -> bytes:
    """Đọc khoá base64 32 byte dùng chung với node."""
    text = path.read_text(encoding="utf-8").strip()
    try:
        secret = base64.b64decode(text, validate=True)
    except (binascii.Error, ValueError) as error:
        raise ValueError(f"{path} is not valid base64") from error
    if len(secret) != SECRET_BYTES:
        raise ValueError(
            f"{path} must decode to exactly 32 bytes, got {len(secret)}"
        )
    return secret


class BleDoorController:
    """Giữ một kết nối thường trực tới node và gửi assertion khi được hỏi."""

    def __init__(
        self,
        *,
        link: ControllerLinkConfig,
        secret: bytes,
        allow_prototype_pad: bool,
        model_name: str,
        model_version: str,
        model_sha256: str,
        calibration_id: str,
    ) -> None:
        self._link = link
        self._secret = secret
        self._allow_prototype_pad = allow_prototype_pad
        self._model_name = model_name
        self._model_version = model_version
        self._model_sha256 = model_sha256
        self._calibration_id = calibration_id

        self._client: BleakClient | None = None
        self._result: asyncio.Future[str] | None = None
        self._backoff = reconnect_delays(random.Random())
        self._next_attempt_monotonic = 0.0
        self._last_attempt_monotonic: float | None = None
        self._closed = False

        self._loop = asyncio.new_event_loop()
        self._thread = threading.Thread(
            target=self._run_loop, name="face-ble", daemon=True
        )
        self._thread.start()

    # ---------- vòng đời luồng ----------

    def _run_loop(self) -> None:
        asyncio.set_event_loop(self._loop)
        self._loop.run_forever()

    def close(self) -> None:
        if self._closed:
            return
        self._closed = True
        try:
            future = asyncio.run_coroutine_threadsafe(self._disconnect(), self._loop)
            future.result(timeout=5.0)
        except Exception:  # noqa: BLE001 - đóng cửa sổ thì không được ném
            LOGGER.debug("BLE disconnect failed during close", exc_info=True)
        self._loop.call_soon_threadsafe(self._loop.stop)
        self._thread.join(timeout=5.0)

    # ---------- cooldown ----------

    def _mark_attempt(self, *, now_monotonic: float) -> None:
        self._last_attempt_monotonic = now_monotonic

    def _cooldown_active(self, *, now_monotonic: float) -> bool:
        if self._last_attempt_monotonic is None:
            return False
        elapsed = now_monotonic - self._last_attempt_monotonic
        return elapsed < float(self._link.unlock_cooldown_seconds)

    # ---------- ký ----------

    def _sign(self, request: UnlockRequest, challenge_id: str, *, issued_at: int) -> str:
        claims = FaceAssertionClaims(
            version=1,
            issuer_id=self._link.issuer_id,
            audience_controller_id=self._link.audience_controller_id,
            key_id=self._link.key_id,
            assertion_id=str(uuid.uuid4()),
            challenge_id=challenge_id,
            subject_id=request.subject_id,
            camera_id=request.camera_id,
            factor="face",
            result="accepted",
            score_ppm=request.score_ppm,
            aggregation=IDENTITY_AGGREGATION,
            model_name=self._model_name,
            model_version=self._model_version,
            model_sha256=self._model_sha256,
            calibration_id=self._calibration_id,
            pad_provider=_PAD_PROVIDER_PROTOTYPE,
            pad_version=_PAD_VERSION_PROTOTYPE,
            pad_result=_PAD_RESULT_PROTOTYPE,
            issued_at_epoch=issued_at,
            expires_at_epoch=issued_at + self._link.assertion_ttl_seconds,
        )
        return sign_face_assertion(
            claims,
            secret=self._secret,
            maximum_ttl_seconds=self._link.assertion_ttl_seconds,
            allow_prototype_pad=self._allow_prototype_pad,
        )

    # ---------- BLE ----------

    def _on_notify(self, _sender: object, data: bytearray) -> None:
        if self._result is None or self._result.done():
            return
        try:
            self._result.set_result(parse_result_notification(bytes(data)))
        except ProtocolError as error:
            self._result.set_exception(error)

    def _on_disconnect(self, _client: BleakClient) -> None:
        self._client = None
        if self._result is not None and not self._result.done():
            self._result.set_exception(BleakError("disconnected mid-unlock"))

    async def _disconnect(self) -> None:
        client, self._client = self._client, None
        if client is not None:
            await client.disconnect()

    async def _ensure_connected(self) -> bool:
        if self._client is not None and self._client.is_connected:
            return True
        if self._loop.time() < self._next_attempt_monotonic:
            return False

        target: object | None = self._link.address
        if target is None:
            target = await BleakScanner.find_device_by_name(
                self._link.device_name, timeout=self._link.connect_timeout_seconds
            )
        if target is None:
            self._next_attempt_monotonic = self._loop.time() + next(self._backoff)
            return False

        client = BleakClient(
            target,
            disconnected_callback=self._on_disconnect,
            timeout=self._link.connect_timeout_seconds,
        )
        await client.connect()
        await client.start_notify(RESULT_UUID, self._on_notify)
        self._client = client
        self._backoff = reconnect_delays(random.Random())
        return True

    async def _unlock(self, request: UnlockRequest) -> DoorStatus:
        if not await self._ensure_connected():
            return DoorStatus.UNAVAILABLE
        client = self._client
        assert client is not None

        mtu = max(int(client.mtu_size), MINIMUM_MTU)
        challenge = (await client.read_gatt_char(CHALLENGE_UUID)).decode("ascii")

        # Ký ngay sau khi đọc challenge: TTL chỉ vài giây.
        token = self._sign(request, challenge, issued_at=int(time.time()))
        frames = build_token_frames(token.encode("ascii"), mtu=mtu)

        self._result = self._loop.create_future()
        for frame in frames:
            await client.write_gatt_char(TOKEN_UUID, frame, response=True)

        name = await asyncio.wait_for(
            self._result, timeout=self._link.unlock_timeout_seconds
        )
        return status_from_coarse_name(name)

    # ---------- API đồng bộ ----------

    def request_unlock(self, request: UnlockRequest) -> DoorStatus:
        if self._closed or not self._link.enabled:
            return DoorStatus.NOT_ATTEMPTED
        now = time.monotonic()
        if self._cooldown_active(now_monotonic=now):
            return DoorStatus.NOT_ATTEMPTED
        self._mark_attempt(now_monotonic=now)

        # Một lần mở cửa được thử đúng một lần. Gửi lại token thứ hai sau khi
        # lần đầu im lặng là cách biến một khuôn mặt thành hai lần mở cửa.
        budget = (
            self._link.connect_timeout_seconds + self._link.unlock_timeout_seconds + 5.0
        )
        try:
            future = asyncio.run_coroutine_threadsafe(self._unlock(request), self._loop)
            return future.result(timeout=budget)
        except asyncio.TimeoutError:
            LOGGER.warning("door did not answer in time")
            return DoorStatus.TIMEOUT
        except (BleakError, OSError, ProtocolError, ValueError) as error:
            LOGGER.warning("BLE unlock failed: %s", error)
            return DoorStatus.UNAVAILABLE
        finally:
            self._result = None


def build_ble_door_controller(config: AppConfig) -> BleDoorController:
    """Dựng controller từ cấu hình đã validate.

    calibration_id chỉ có khi threshold_calibrated là true, và load_config đã
    bắt buộc điều đó trước khi controller_link.enabled được chấp nhận.
    """
    link = config.controller_link
    if link.hmac_key_file is None:
        raise ValueError("controller_link.hmac_key_file is required")
    if config.recognition.calibration_id is None:
        raise ValueError(
            "the controller link needs a calibrated threshold artifact"
        )
    return BleDoorController(
        link=link,
        secret=load_link_secret(link.hmac_key_file),
        allow_prototype_pad=config.authorization.prototype_profile,
        model_name=config.recognition.model_name,
        model_version=config.recognition.model_version,
        model_sha256=file_sha256(config.recognition.model_path),
        calibration_id=config.recognition.calibration_id,
    )
```

- [ ] **Step 4: Chạy để thấy xanh**

```bash
cd /home/huynn/smart_home/secure-face-access-3ddfa
python -m pytest tests/test_ble_controller.py -q
```

Expected: 5 passed. Test cuối mất khoảng 1-2 giây vì phải chờ scan hết hạn.

Nếu `FaceAssertionClaims(...)` báo thiếu hoặc thừa tham số, chạy:

```bash
python -c "import dataclasses, face_access.face_assertion as m; print([f.name for f in dataclasses.fields(m.FaceAssertionClaims)])"
```

và sắp lại đúng 21 field theo tên đã in ra. Danh sách phải trùng với 21 khoá trong `docs/face_assertion_v1_test_vector.json`.

- [ ] **Step 5: Commit**

```bash
cd /home/huynn/smart_home
git add secure-face-access-3ddfa/src/face_access/ble_controller.py \
        secure-face-access-3ddfa/tests/test_ble_controller.py
git commit -m "feat: send signed Face Assertions to the door controller over BLE"
```

---

## Task 15: Nối cửa vào pipeline nhận diện

Điểm nối là dòng 178-179 của `pipeline.py`:

```python
                if auth.face_assertion_eligible:
                    label = f"{label} | FACE FACTOR ELIGIBLE"
```

`auth.face_assertion_eligible` đã là kết luận đầy đủ của `AuthorizationPolicy`: khớp mặt, ngưỡng đã hiệu chuẩn, liveness đạt, và chính sách PAD thoả mãn. Không thêm điều kiện nào ở đây nữa — thêm là tạo ra một chính sách thứ hai không ai đọc.

Một `AttendanceCooldown` **riêng**, khoá `"unlock"`, ngăn một khuôn mặt đứng trước camera gõ cửa 30 lần một giây. Không dùng chung với cooldown điểm danh 60 giây: hai con số này phục vụ hai mục đích khác nhau và người dùng đã chọn 10 giây cho cửa.

**Files:**
- Modify: `secure-face-access-3ddfa/src/face_access/door.py`
- Modify: `secure-face-access-3ddfa/src/face_access/pipeline.py:29-42` (chữ ký `__init__`), `:73` (cooldown), `:178-179` (điểm nối)
- Test: `secure-face-access-3ddfa/tests/test_door.py`, `secure-face-access-3ddfa/tests/test_pipeline_door.py`

**Interfaces:**
- Consumes: `DoorController`, `NullDoorController`, `UnlockRequest`, `DoorStatus` (Task 12); `AttendanceCooldown.should_record(person_id, event_type, occurred_at)`.
- Produces:
  - `def score_to_ppm(score: float) -> int`
  - `def build_unlock_request(*, person_id: str, score: float, camera_id: str, occurred_at: datetime) -> UnlockRequest`
  - `RecognitionPipeline.__init__(..., door: DoorController | None = None)`

- [ ] **Step 1: Viết test đỏ cho hai helper thuần**

Thêm vào `secure-face-access-3ddfa/tests/test_door.py`:

```python
def test_score_to_ppm_clamps_into_the_protocol_range() -> None:
    from face_access.door import score_to_ppm

    assert score_to_ppm(0.812345) == 812345
    assert score_to_ppm(0.0) == 0
    assert score_to_ppm(1.0) == 1_000_000
    # Cosine có thể âm, score_ppm trong fa1 thì không.
    assert score_to_ppm(-0.4) == 0
    assert score_to_ppm(1.4) == 1_000_000


def test_build_unlock_request_carries_the_identity_and_the_camera() -> None:
    from datetime import datetime, timezone

    from face_access.door import build_unlock_request

    occurred_at = datetime(2026, 8, 9, 7, 30, tzinfo=timezone.utc)
    request = build_unlock_request(
        person_id="person-123",
        score=0.812345,
        camera_id="laptop-webcam",
        occurred_at=occurred_at,
    )
    assert request.subject_id == "person-123"
    assert request.score_ppm == 812345
    assert request.camera_id == "laptop-webcam"
    assert request.requested_at == occurred_at
```

- [ ] **Step 2: Viết test đỏ cho điểm nối**

Tạo `secure-face-access-3ddfa/tests/test_pipeline_door.py`. Các fake ở đây sao lại đúng bộ fake đã dùng ở `tests/test_pipeline_security.py:21-64` — cố tình lặp lại thay vì import chéo giữa hai file test, để mỗi file test đọc được độc lập:

```python
from __future__ import annotations

from pathlib import Path

import numpy as np

from face_access.config import (
    AppConfig,
    AuthorizationConfig,
    CameraConfig,
    ControllerLinkConfig,
    DatabaseConfig,
    RecognitionConfig,
    SecurityConfig,
    ThreeDdfaConfig,
)
from face_access.domain import BoundingBox, TemplateRecord
from face_access.door import DoorStatus, UnlockRequest
from face_access.pipeline import RecognitionPipeline
from face_access.threeddfa import FaceGeometry


class _Repository:
    def __init__(self, templates: list[TemplateRecord]) -> None:
        self.templates = templates
        self.events: list[dict[str, object]] = []

    def list_active_templates(
        self, *, model_name: str, model_version: str
    ) -> list[TemplateRecord]:
        return self.templates

    def record_event(self, **event: object) -> str:
        self.events.append(event)
        return "event-1"


class _Analyzer:
    def __init__(self, yaws: list[float]) -> None:
        self.yaws = iter(yaws)

    def analyze(self, frame: np.ndarray) -> list[FaceGeometry]:
        return [
            FaceGeometry(
                box=BoundingBox(0.0, 0.0, 64.0, 64.0),
                landmarks=np.zeros((3, 68), dtype=np.float32),
                yaw_deg=next(self.yaws),
                pitch_deg=0.0,
                roll_deg=0.0,
            )
        ]


class _Recognizer:
    def __init__(self, embedding: np.ndarray) -> None:
        self.embedding = embedding

    def extract(
        self, frame: np.ndarray, box: BoundingBox, landmarks: np.ndarray
    ) -> np.ndarray:
        return self.embedding


class _RecordingDoor:
    def __init__(self, status: DoorStatus = DoorStatus.GRANTED) -> None:
        self.requests: list[UnlockRequest] = []
        self.status = status
        self.closed = False

    def request_unlock(self, request: UnlockRequest) -> DoorStatus:
        self.requests.append(request)
        return self.status

    def close(self) -> None:
        self.closed = True


def _config(tmp_path: Path, *, unlock_cooldown_seconds: int) -> AppConfig:
    return AppConfig(
        camera=CameraConfig(source="0", camera_id="test-camera"),
        three_ddfa=ThreeDdfaConfig(root=tmp_path),
        recognition=RecognitionConfig(
            model_path=tmp_path / "sface.onnx",
            model_version="test",
            cosine_threshold=0.7,
            second_best_margin=0.1,
            threshold_calibrated=True,
            calibration_id="test-calibration",
            temporal_window=3,
            temporal_hits=2,
            min_face_size=20,
            blur_variance_threshold=0.02,
            min_face_brightness=45.0,
            max_face_brightness=210.0,
            min_face_contrast=20.0,
        ),
        security=SecurityConfig(master_key_file=tmp_path / "key"),
        database=DatabaseConfig(url="sqlite://"),
        authorization=AuthorizationConfig(
            attendance_cooldown_seconds=60,
            face_assertion_enabled=True,
            require_pad_for_assertion=False,
            prototype_profile=True,
        ),
        controller_link=ControllerLinkConfig(
            unlock_cooldown_seconds=unlock_cooldown_seconds
        ),
        project_root=tmp_path,
    )


def _frame() -> np.ndarray:
    checker = np.indices((64, 64)).sum(axis=0) % 2
    gray = np.where(checker == 0, 60, 190).astype(np.uint8)
    return np.repeat(gray[:, :, None], 3, axis=2)


def _pipeline(tmp_path: Path, door: object | None, *, cooldown: int) -> RecognitionPipeline:
    a = np.array([1.0, 0.0], dtype=np.float32)
    return RecognitionPipeline(
        config=_config(tmp_path, unlock_cooldown_seconds=cooldown),
        repository=_Repository([TemplateRecord("person-a", "Alice", "a1", a)]),  # type: ignore[arg-type]
        analyzer=_Analyzer([0.0, -30.0, 30.0, 0.0, -30.0, 30.0]),  # type: ignore[arg-type]
        recognizer=_Recognizer(a),  # type: ignore[arg-type]
        door=door,  # type: ignore[arg-type]
    )


def test_eligible_face_asks_the_door(tmp_path: Path) -> None:
    door = _RecordingDoor()
    pipeline = _pipeline(tmp_path, door, cooldown=10)
    frame = _frame()
    for _ in range(6):
        decisions = pipeline.process(frame)

    assert len(door.requests) == 1
    assert door.requests[0].subject_id == "person-a"
    assert door.requests[0].camera_id == "test-camera"
    assert 700_000 <= door.requests[0].score_ppm <= 1_000_000
    assert "DOOR GRANTED" in decisions[0].label


def test_the_cooldown_stops_a_face_from_knocking_every_frame(tmp_path: Path) -> None:
    door = _RecordingDoor()
    pipeline = _pipeline(tmp_path, door, cooldown=3600)
    frame = _frame()
    for _ in range(6):
        pipeline.process(frame)

    assert len(door.requests) == 1


def test_a_pipeline_without_a_door_still_runs(tmp_path: Path) -> None:
    pipeline = _pipeline(tmp_path, None, cooldown=10)
    frame = _frame()
    for _ in range(6):
        decisions = pipeline.process(frame)

    # NullDoorController trả NOT_ATTEMPTED, nên nhãn không được nói gì về cửa.
    assert "DOOR" not in decisions[0].label
```

Chuỗi yaw `[0, -30, 30, ...]` là chuỗi làm `PoseChallenge` chuyển sang `PASSED`, sao từ `tests/test_pipeline_security.py:111`. Sáu khung hình cho đủ chỗ để consensus (2/3) và challenge cùng đạt.

- [ ] **Step 3: Chạy để thấy đỏ**

```bash
cd /home/huynn/smart_home/secure-face-access-3ddfa
python -m pytest tests/test_door.py tests/test_pipeline_door.py -q
```

Expected: FAIL — `ImportError: cannot import name 'score_to_ppm'` và `TypeError: __init__() got an unexpected keyword argument 'door'`.

- [ ] **Step 4: Thêm hai helper vào `door.py`**

Thêm vào cuối `secure-face-access-3ddfa/src/face_access/door.py`:

```python
SCORE_PPM_SCALE = 1_000_000


def score_to_ppm(score: float) -> int:
    """Đổi cosine similarity sang phần triệu cho trường score_ppm của fa1.

    Cosine có thể âm; score_ppm là số nguyên không dấu. Kẹp thay vì ném lỗi:
    một điểm số kỳ lạ không phải lý do để làm sập vòng lặp camera.
    """
    scaled = round(float(score) * SCORE_PPM_SCALE)
    return max(0, min(SCORE_PPM_SCALE, scaled))


def build_unlock_request(
    *, person_id: str, score: float, camera_id: str, occurred_at: datetime
) -> UnlockRequest:
    return UnlockRequest(
        subject_id=person_id,
        score_ppm=score_to_ppm(score),
        camera_id=camera_id,
        requested_at=occurred_at,
    )
```

`datetime` đã được import ở đầu `door.py` từ Task 12; nếu chưa thì thêm `from datetime import datetime`.

- [ ] **Step 5: Nối vào `pipeline.py`**

Thêm import:

```python
from .door import (
    DoorController,
    DoorStatus,
    NullDoorController,
    build_unlock_request,
)
```

Đổi chữ ký `__init__` (dòng 33-42) để nhận thêm tham số cuối, giữ nguyên `*` keyword-only đã có:

```python
        recognizer: SFaceRecognizer,
        door: DoorController | None = None,
    ) -> None:
```

Sau dòng 73 (`self.cooldown = ...`) thêm:

```python
        self.door: DoorController = door if door is not None else NullDoorController()
        # Cooldown riêng cho cửa. Không dùng chung với cooldown điểm danh: một
        # cái đếm lần ghi công, một cái đếm lần gõ cửa.
        self.unlock_cooldown = AttendanceCooldown(
            seconds=config.controller_link.unlock_cooldown_seconds
        )
```

Thay khối ở dòng 178-179 bằng:

```python
                if auth.face_assertion_eligible:
                    label = f"{label} | FACE FACTOR ELIGIBLE"
                    requested_at = datetime.now(UTC)
                    if self.unlock_cooldown.should_record(
                        consensus.person_id, "unlock", requested_at
                    ):
                        status = self.door.request_unlock(
                            build_unlock_request(
                                person_id=consensus.person_id,
                                score=consensus.mean_score,
                                camera_id=self.config.camera.camera_id,
                                occurred_at=requested_at,
                            )
                        )
                        if status is not DoorStatus.NOT_ATTEMPTED:
                            label = f"{label} | DOOR {status.value.upper()}"
                            decision_reason = f"{auth.reason}|door_{status.value}"
```

`requested_at` là một `datetime.now(UTC)` mới, không tái dùng biến `occurred_at` ở dòng 166 — biến đó chỉ tồn tại bên trong nhánh `if auth.attendance_accepted:` và có thể chưa được gán.

- [ ] **Step 6: Chạy để thấy xanh**

```bash
cd /home/huynn/smart_home/secure-face-access-3ddfa
python -m pytest -q
```

Expected: tất cả PASS, kể cả `tests/test_pipeline_security.py` vốn dựng `RecognitionPipeline` không truyền `door`.

- [ ] **Step 7: Commit**

```bash
cd /home/huynn/smart_home
git add secure-face-access-3ddfa/src/face_access/door.py \
        secure-face-access-3ddfa/src/face_access/pipeline.py \
        secure-face-access-3ddfa/tests/test_door.py \
        secure-face-access-3ddfa/tests/test_pipeline_door.py
git commit -m "feat: ask the door controller to unlock when a face becomes an eligible factor"
```

---

## Task 16: Lệnh `score-probes` và cờ `--controller`

`calibrate-scores` cần một file CSV điểm số, nhưng trong repo không có gì sinh ra file đó. Không có lệnh này thì Task 17 không chạy được, và `face_assertion_enabled` sẽ mãi mãi bị `config.py:244` chặn.

Bố cục thư mục probe:

```
probes/
├── development/
│   ├── person-a/session-01/img_0001.jpg
│   └── __unknown__/session-01/img_0007.jpg
└── evaluation/
    └── person-a/session-02/img_0003.jpg
```

`__unknown__` là `UNKNOWN_PERSON_ID` trong `calibration.py`. Ảnh đặt dưới thư mục đó là các khuôn mặt **không** có trong CSDL — chúng là thứ đo ra FPIR. `_select_operating_point` đòi ít nhất `ceil(1/target_fpir)` probe unknown, nên với `target_fpir=0.05` cần tối thiểu 20.

Mỗi ảnh sinh **một dòng cho mỗi người trong CSDL**, điểm là max trên các template của người đó — đúng ngữ nghĩa `max_template_per_identity` mà `rank_identity_matches` đã cài.

**Files:**
- Modify: `secure-face-access-3ddfa/src/face_access/cli.py:1-31` (imports), `:265-290` (`cmd_run`), `:337-339` (parser `run`), `:328` (thêm parser mới)
- Delete: `secure-face-access-3ddfa/src/face_access/cli.py.orig`
- Test: `secure-face-access-3ddfa/tests/test_score_probes.py`

**Interfaces:**
- Consumes: `rank_identity_matches` (`matching.py:22`), `_models`, `_quality_gate`, `build_repository`, `verify_model_integrity`, `build_ble_door_controller` (Task 14), `NullDoorController` (Task 12).
- Produces: `def cmd_score_probes(args: argparse.Namespace) -> int`; lệnh CLI `face-access score-probes`.

- [ ] **Step 1: Xoá file rác**

```bash
cd /home/huynn/smart_home
git rm --cached secure-face-access-3ddfa/src/face_access/cli.py.orig 2>/dev/null || true
rm -f secure-face-access-3ddfa/src/face_access/cli.py.orig
```

Một bản `.orig` nằm cạnh `cli.py` là bản sao chưa merge của một file đang sống. Nó không được import, nhưng nó sẽ được đọc bởi người tiếp theo tưởng nó là thật.

- [ ] **Step 2: Viết test đỏ cho hợp đồng CSV**

Tạo `secure-face-access-3ddfa/tests/test_score_probes.py`:

```python
from __future__ import annotations

from pathlib import Path

from face_access.calibration import read_identity_scores
from face_access.cli import SCORE_CSV_HEADER, build_parser


def test_the_score_command_is_registered() -> None:
    args = build_parser().parse_args(
        ["score-probes", "--probes", "probes", "--output", "scores.csv"]
    )
    assert args.command == "score-probes"
    assert args.probes == "probes"
    assert args.overwrite is False


def test_the_header_is_exactly_what_the_calibrator_reads(tmp_path: Path) -> None:
    path = tmp_path / "scores.csv"
    lines = [",".join(SCORE_CSV_HEADER)]
    lines.append("development,p1.jpg,s1,person-a,person-a,0.9012345678901234")
    lines.append("development,p1.jpg,s1,person-a,person-b,0.11")
    lines.append("development,p2.jpg,s2,__unknown__,person-a,0.31")
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")

    scores = read_identity_scores(path)

    assert len(scores) == 3
    assert scores[0].split == "development"
    assert scores[0].probe_person_id == "person-a"
    assert scores[0].candidate_person_id == "person-a"
    # Ngưỡng được so bằng abs_tol=1e-12 ở config.py, nên CSV phải giữ đủ chữ số.
    assert scores[0].score == 0.9012345678901234


def test_run_accepts_an_explicit_controller_flag() -> None:
    parser = build_parser()
    assert parser.parse_args(["run"]).controller is None
    assert parser.parse_args(["run", "--controller"]).controller is True
    assert parser.parse_args(["run", "--no-controller"]).controller is False
```

- [ ] **Step 3: Chạy để thấy đỏ**

```bash
cd /home/huynn/smart_home/secure-face-access-3ddfa
python -m pytest tests/test_score_probes.py -q
```

Expected: `ImportError: cannot import name 'SCORE_CSV_HEADER'`.

- [ ] **Step 4: Viết lệnh**

Trong `secure-face-access-3ddfa/src/face_access/cli.py`, thêm `import csv` vào nhóm thư viện chuẩn (sau `import argparse`), và thêm các import nội bộ:

```python
from .ble_controller import build_ble_door_controller
from .door import DoorController, NullDoorController
from .matching import rank_identity_matches
```

Thêm hằng số cạnh `_config` (sau dòng 35):

```python
SCORE_CSV_HEADER = (
    "split",
    "probe_id",
    "probe_session_id",
    "probe_person_id",
    "candidate_person_id",
    "score",
)
_IMAGE_SUFFIXES = frozenset({".jpg", ".jpeg", ".png", ".bmp"})
_SPLITS = frozenset({"development", "evaluation"})
```

Thêm hàm mới ngay trước `cmd_enroll` (trước dòng 158):

```python
def cmd_score_probes(args: argparse.Namespace) -> int:
    """Chấm điểm từng ảnh probe với mọi danh tính đã đăng ký.

    Bố cục bắt buộc: <probes>/<split>/<person_id>/<session_id>/<image>.
    Dùng __unknown__ làm person_id cho các khuôn mặt không có trong CSDL —
    chúng là thứ đo ra FPIR.
    """
    config = _config(args.config)
    verify_model_integrity(config)
    repository = build_repository(config)
    templates = repository.list_active_templates(
        model_name=config.recognition.model_name,
        model_version=config.recognition.model_version,
    )
    if not templates:
        raise ValueError("no active templates; enroll people before scoring probes")

    root = Path(args.probes).expanduser().resolve()
    if not root.is_dir():
        raise NotADirectoryError(f"probe directory not found: {root}")
    output_path = Path(args.output).expanduser().resolve()
    if output_path.exists() and not args.overwrite:
        raise FileExistsError(f"score file already exists: {output_path}")

    analyzer, recognizer = _models(config)
    quality_gate = _quality_gate(config)
    written = 0
    skipped = 0
    output_path.parent.mkdir(parents=True, exist_ok=True)
    with output_path.open("w", encoding="utf-8", newline="") as handle:
        writer = csv.writer(handle)
        writer.writerow(SCORE_CSV_HEADER)
        for image_path in sorted(root.rglob("*")):
            if not image_path.is_file():
                continue
            if image_path.suffix.lower() not in _IMAGE_SUFFIXES:
                continue
            relative = image_path.relative_to(root)
            if len(relative.parts) != 4:
                raise ValueError(
                    "expected <split>/<person_id>/<session_id>/<image>, "
                    f"got {relative.as_posix()}"
                )
            split, probe_person_id, session_id, _ = relative.parts
            if split not in _SPLITS:
                raise ValueError(f"split must be one of {sorted(_SPLITS)}, got {split!r}")
            frame = cv2.imread(str(image_path), cv2.IMREAD_COLOR)
            if frame is None:
                raise ValueError(f"cannot decode image: {image_path}")
            geometries = analyzer.analyze(frame)
            if len(geometries) != 1:
                print(
                    f"skip {relative.as_posix()}: found {len(geometries)} faces",
                    file=sys.stderr,
                )
                skipped += 1
                continue
            geometry = geometries[0]
            quality = quality_gate.evaluate(frame, geometry)
            if not quality.passed:
                print(f"skip {relative.as_posix()}: {quality.reason}", file=sys.stderr)
                skipped += 1
                continue
            embedding = recognizer.extract(frame, geometry.box, geometry.landmarks)
            for score, template in rank_identity_matches(embedding, templates):
                writer.writerow(
                    [
                        split,
                        relative.as_posix(),
                        f"{split}/{probe_person_id}/{session_id}",
                        probe_person_id,
                        template.person_id,
                        repr(float(score)),
                    ]
                )
                written += 1
    print(f"wrote {written} rows to {output_path}; skipped {skipped} probes")
    return 0
```

`repr(float(score))` chứ không phải `f"{score:.6f}"`: `config.py:203-214` so ngưỡng với `abs_tol=1e-12`, nên điểm số phải round-trip được.

Sửa `cmd_run` (dòng 265-290) thành:

```python
def cmd_run(args: argparse.Namespace) -> int:
    config = _config(args.config)
    use_controller = (
        config.controller_link.enabled if args.controller is None else bool(args.controller)
    )
    if use_controller and not config.controller_link.enabled:
        raise ValueError("--controller requires controller_link.enabled in the config")
    door: DoorController = (
        build_ble_door_controller(config) if use_controller else NullDoorController()
    )
    repository = build_repository(config)
    analyzer, recognizer = _models(config)
    pipeline = RecognitionPipeline(
        config=config,
        repository=repository,
        analyzer=analyzer,
        recognizer=recognizer,
        door=door,
    )
    pipeline.refresh_templates(force=True)
    try:
        with OpenCvFrameSource(
            config.camera.source,
            width=config.camera.width,
            height=config.camera.height,
            reconnect_delay_seconds=config.camera.reconnect_delay_seconds,
        ) as source:
            for captured in source.frames():
                decisions = pipeline.process(captured.image)
                if args.preview:
                    preview = draw_decisions(captured.image, decisions)
                    cv2.imshow("Secure Face Access - q to quit", preview)
                    if cv2.waitKey(1) & 0xFF == ord("q"):
                        break
    finally:
        door.close()
        cv2.destroyAllWindows()
    return 0
```

Đăng ký lệnh trong `build_parser()`, sau khối `calibrate` (dòng 328):

```python
    score_probes = sub.add_parser("score-probes")
    score_probes.add_argument("--probes", required=True)
    score_probes.add_argument("--output", required=True)
    score_probes.add_argument("--overwrite", action="store_true")
    score_probes.set_defaults(func=cmd_score_probes)
```

và thêm hai cờ vào `run` (dòng 337-339):

```python
    run = sub.add_parser("run")
    run.add_argument("--preview", action="store_true")
    # Mặc định None nghĩa là "theo config". Hai cờ này để ép bằng tay khi bring-up.
    run.add_argument("--controller", dest="controller", action="store_true", default=None)
    run.add_argument("--no-controller", dest="controller", action="store_false")
    run.set_defaults(func=cmd_run)
```

- [ ] **Step 5: Chạy để thấy xanh**

```bash
cd /home/huynn/smart_home/secure-face-access-3ddfa
python -m pytest -q
python -m face_access.cli --help 2>/dev/null || python -c "from face_access.cli import build_parser; build_parser().parse_args(['--help'])"
```

Expected: test PASS; phần help liệt kê `score-probes` giữa `calibrate-scores` và `enroll`.

- [ ] **Step 6: Commit**

```bash
cd /home/huynn/smart_home
git add -A secure-face-access-3ddfa/src/face_access/cli.py \
           secure-face-access-3ddfa/tests/test_score_probes.py
git add -A secure-face-access-3ddfa/src/face_access/
git commit -m "feat: add score-probes and a controller switch to the CLI"
```

---

## Task 17: Hiệu chuẩn ngưỡng, ghim danh tính mô hình, và chạy thật

Đây là task duy nhất không viết code. Nó biến hệ thống từ "biên dịch được" thành "mở được cửa", và nó là chỗ hai đầu Python/C được ghim vào cùng một cặp giá trị. Trước task này, `CONFIG_ACCESS_FACE_MODEL_SHA256` và `CONFIG_ACCESS_FACE_CALIBRATION_ID` đều rỗng, nghĩa là node từ chối **mọi** assertion. Đó là trạng thái đúng cho một hệ thống chưa hiệu chuẩn.

**Files:**
- Create: `secure-face-access-3ddfa/calibration/prototype-fpir05.json` (sinh ra bởi lệnh, không viết tay)
- Create: `/home/huynn/smart_home/docs/FACE_UNLOCK_BRINGUP.md`
- Modify: `secure-face-access-3ddfa/config.yaml` (file cục bộ, **không** commit)
- Modify: `node_rfid_finger_print/sdkconfig.defaults`

**Interfaces:**
- Consumes: `face-access score-probes`, `face-access calibrate-scores` (Task 16); `CONFIG_ACCESS_FACE_MODEL_SHA256`, `CONFIG_ACCESS_FACE_CALIBRATION_ID` (Task 8).
- Produces: `calibration_id` và `model_sha256` dùng chung cho cả hai đầu.

- [ ] **Step 1: Sinh khoá dùng chung và nạp vào cả hai phía**

```bash
cd /home/huynn/smart_home/secure-face-access-3ddfa
mkdir -p secrets
openssl rand 32 | base64 > secrets/controller_link.b64
chmod 600 secrets/controller_link.b64
python - <<'PY'
import base64, pathlib
raw = base64.b64decode(pathlib.Path("secrets/controller_link.b64").read_text().strip())
assert len(raw) == 32, len(raw)
print("hex for the NVS CSV:", raw.hex())
PY
```

Dán chuỗi hex vào dòng `face_hmac_key,data,hex2bin,...` của file CSV NVS theo `CONFIG_REQUIRED.md` §4.2, rồi nạp vào node. Khoá này khác khoá `hmac_key` của gateway và khác master key AES-GCM của template sinh trắc — dùng lại một trong hai khoá kia là làm hỏng ranh giới giữa ba hệ thống.

Kiểm tra `secrets/` đã nằm trong `.gitignore`:

```bash
cd /home/huynn/smart_home/secure-face-access-3ddfa
git check-ignore -v secrets/controller_link.b64
```

Expected: in ra dòng quy tắc `.gitignore` đang khớp. Nếu không in gì, **dừng lại** và thêm `secrets/` vào `.gitignore` trước khi làm tiếp.

- [ ] **Step 2: Thu ảnh probe**

Cần tối thiểu:
- 2-3 người đã enroll, mỗi người ≥ 2 session chụp khác nhau (khác ngày, khác ánh sáng), mỗi session ≥ 5 ảnh.
- **≥ 20 ảnh `__unknown__`** — người không có trong CSDL. `_select_operating_point` đòi `ceil(1/0.05) = 20`; dưới ngưỡng đó lệnh sẽ từ chối chạy.
- Chia đôi thành `development/` và `evaluation/`. Không để cùng một session xuất hiện ở cả hai bên.

```
secure-face-access-3ddfa/probes/
├── development/{person-id}/{session}/*.jpg
└── evaluation/{person-id}/{session}/*.jpg
```

Ảnh nhân viên không được upload lên Kaggle, Hugging Face, Roboflow hay bất kỳ dịch vụ nào. Thêm `probes/` vào `.gitignore`.

- [ ] **Step 3: Chấm điểm và hiệu chuẩn**

```bash
cd /home/huynn/smart_home/secure-face-access-3ddfa
face-access score-probes --probes probes --output calibration/scores.csv
face-access calibrate-scores \
  --scores calibration/scores.csv \
  --output calibration/prototype-fpir05.json \
  --target-fpir 0.05
```

Expected: một dòng dạng `calibration_id=<uuid> cosine_threshold=... second_best_margin=... observed_fpir=... observed_fnir=... artifact_sha256=<64 hex>`.

Nếu `calibrate-scores` báo không đủ probe unknown, quay lại Step 2 và chụp thêm. Đừng hạ `--target-fpir` để lách: hạ nó xuống nghĩa là chấp nhận cửa mở cho người lạ thường xuyên hơn.

- [ ] **Step 4: Điền vào `config.yaml`**

Đọc giá trị **từ file artifact**, không phải từ dòng in ra màn hình — dòng in dùng `%.12g` và có thể làm tròn, trong khi `config.py:203-214` so bằng `abs_tol=1e-12`:

```bash
cd /home/huynn/smart_home/secure-face-access-3ddfa
python - <<'PY'
import json, pathlib
a = json.loads(pathlib.Path("calibration/prototype-fpir05.json").read_text())
print("cosine_threshold:", repr(a["cosine_threshold"]))
print("second_best_margin:", repr(a["second_best_margin"]))
print("calibration_id:", a["calibration_id"])
print("model_sha256:", a["model_sha256"])
PY
sha256sum calibration/prototype-fpir05.json
```

Cập nhật `config.yaml` cục bộ:

```yaml
recognition:
  cosine_threshold: <copy repr>
  second_best_margin: <copy repr>
  threshold_calibrated: true
  calibration_file: calibration/prototype-fpir05.json
  calibration_sha256: <sha256sum của file artifact>

authorization:
  face_assertion_enabled: true
  require_pad_for_assertion: false
  prototype_profile: true

controller_link:
  enabled: true
  device_name: SH-<8 hex mà node quảng bá>
  hmac_key_file: secrets/controller_link.b64
  audience_controller_id: door_node_1
```

Kiểm tra config nạp được:

```bash
python -c "from pathlib import Path; from face_access.config import load_config; c = load_config(Path('config.yaml')); print(c.recognition.calibration_id, c.controller_link.enabled)"
```

Expected: in ra `calibration_id` và `True`. Nếu báo `calibration artifact does not match model, aggregation, threshold, or margin` thì `cosine_threshold` trong YAML đã bị làm tròn — chép lại từ JSON.

- [ ] **Step 5: Ghim vào firmware**

Thêm hai dòng vào `node_rfid_finger_print/sdkconfig.defaults`, dùng đúng hai giá trị vừa in ra ở Step 4:

```
CONFIG_ACCESS_FACE_MODEL_SHA256="<model_sha256, 64 chữ hex thường>"
CONFIG_ACCESS_FACE_CALIBRATION_ID="<calibration_id, UUID chuẩn>"
```

Nạp lại firmware:

```bash
cd /home/huynn/smart_home/node_rfid_finger_print
rm -f sdkconfig.esp32-s3-devkitc-1
~/.platformio/penv/bin/pio run -e esp32-s3-devkitc-1 -t upload
~/.platformio/penv/bin/pio device monitor -e esp32-s3-devkitc-1
```

Expected trong log: dòng khởi tạo của `face_gatt` và tên quảng bá `SH-<8 hex>`. Chép tên đó vào `controller_link.device_name` nếu Step 4 mới đoán.

- [ ] **Step 6: Kiểm tra tầng BLE trước khi kiểm tra khuôn mặt**

```bash
cd /home/huynn/smart_home/secure-face-access-3ddfa
python - <<'PY'
import asyncio
from bleak import BleakScanner
from face_access.ble_protocol import SERVICE_UUID

async def main() -> None:
    devices = await BleakScanner.discover(timeout=8.0, return_adv=True)
    for device, adv in devices.values():
        if SERVICE_UUID.lower() in [u.lower() for u in adv.service_uuids]:
            print("found:", device.address, device.name, adv.rssi)
asyncio.run(main())
PY
```

Expected: đúng một dòng, tên `SH-<8 hex>`. Không thấy gì thì lỗi nằm ở firmware/quảng bá, không phải ở nhận diện — sửa xong đây rồi mới đi tiếp.

- [ ] **Step 7: Chạy thật**

```bash
cd /home/huynn/smart_home/secure-face-access-3ddfa
face-access run --preview --controller
```

Expected: khi một khuôn mặt đã đăng ký được xác nhận, khung hình hiện `... | FACE FACTOR ELIGIBLE | DOOR GRANTED`, relay đóng 5 giây rồi nhả, và log node ghi một dòng có `assertion` cùng 8 ký tự đầu của `assertion_id`.

- [ ] **Step 8: Đi qua checklist bring-up**

Tạo `/home/huynn/smart_home/docs/FACE_UNLOCK_BRINGUP.md` với nội dung:

```markdown
# Face Unlock — checklist nghiệm thu Phase 1

Mỗi mục phải quan sát được trên phần cứng thật, không suy ra từ code.

| # | Việc phải làm | Kết quả mong đợi |
|---|---|---|
| 1 | Khuôn mặt đã đăng ký, đứng yên trước webcam | Relay đóng 5 giây rồi tự nhả; nhãn `DOOR GRANTED` |
| 2 | Giữ nguyên khuôn mặt đó thêm 1 phút | Đúng **một** lần mở nữa sau 10 giây cooldown, không phải mỗi khung hình |
| 3 | Người lạ (không enroll) đứng trước webcam | Không có yêu cầu nào gửi đi; relay không nhúc nhích |
| 4 | Rút dongle BLE giữa lúc đang chạy | Nhãn chuyển sang `DOOR UNAVAILABLE`; pipeline không sập; relay không mở |
| 5 | Tắt nguồn node, để laptop chạy tiếp 2 phút, bật lại node | Laptop tự kết nối lại; lần mở tiếp theo thành công |
| 6 | Gửi lại đúng một token đã dùng (dùng script thủ công) | Node từ chối; log ghi lý do replay |
| 7 | Chỉnh đồng hồ laptop lệch +10 giây rồi thử mở | Node từ chối vì lệch giờ vượt 2 giây |
| 8 | Cắt kết nối giữa chừng sau khi gửi BEGIN, không gửi COMMIT | Sau 3 giây node tự dọn bộ đệm; lần mở kế tiếp vẫn thành công |
| 9 | Gửi 8 token sai chữ ký liên tiếp | Node ngắt liên kết và chặn 30 giây; thẻ RFID và vân tay vẫn hoạt động bình thường trong lúc bị chặn |
| 10 | Quẹt thẻ RFID và quét vân tay như cũ | Cả hai vẫn mở cửa; tính năng mặt không làm hỏng đường cũ |

## Điều hệ thống này **không** làm

Prototype Phase 1 ký assertion với `pad_result: "not_run"`. Không có chống giả mạo
trình bày. Một tấm ảnh in hoặc một màn hình điện thoại đưa trước webcam sẽ mở được
cửa. `PoseChallenge` bắt được người đứng im nhưng không bắt được ảnh được xoay.

Vì vậy: chỉ chạy cấu hình này trên bàn thí nghiệm hoặc trên một cánh cửa mà việc
mở nhầm không gây hậu quả. Trước khi dùng cho cửa thật, phải thay
`pad_provider: "pose_challenge"` bằng một PAD thật và đặt lại
`require_pad_for_assertion: true`, `prototype_profile: false`.

Ngoài ra, GATT Phase 1 không bonding và không mã hoá, nên `subject_id` đi qua
sóng dưới dạng rõ. Ai bắt sóng ở gần đó đọc được ai vừa mở cửa lúc mấy giờ.
```

- [ ] **Step 9: Commit**

```bash
cd /home/huynn/smart_home
git add docs/FACE_UNLOCK_BRINGUP.md node_rfid_finger_print/sdkconfig.defaults
git commit -m "docs: pin the calibrated model identity and add the face unlock bring-up checklist"
```

`config.yaml`, `secrets/`, `probes/` và `calibration/scores.csv` **không** được commit. File artifact `calibration/prototype-fpir05.json` thì nên commit — nó không chứa ảnh, chỉ chứa ngưỡng và các số liệu FPIR/FNIR, và nó là thứ `calibration_sha256` đang ghim.
