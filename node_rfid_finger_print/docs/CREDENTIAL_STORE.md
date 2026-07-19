# Access credential store

The firmware fails closed unless the `access_auth` NVS namespace contains all of the following:

| NVS key | Type | Meaning |
|---|---|---|
| `hmac_key` | blob, exactly 32 bytes | Per-home random HMAC-SHA256 key; an all-zero key is rejected. |
| `rfid_count` | `u8`, 0–32 | Number of RFID allowlist hashes. |
| `fp_count` | `u8`, 0–32 | Number of fingerprint allowlist hashes. |
| `rfid00` … `rfid31` | string | `sha256:` plus 64 lowercase hexadecimal HMAC characters. |
| `fp00` … `fp31` | string | Same hash format for fingerprint page IDs. |

RFID hashes are HMAC-SHA256 over the validated 4/7/10-byte ISO14443A UID. Fingerprint hashes are
HMAC-SHA256 over the two-byte big-endian TZM1026 page ID. Raw UIDs and fingerprint templates are not
stored or transmitted.

## Deliberate one-time local bootstrap

Bootstrap is available only while the `access_auth` namespace is completely
absent. It is not an automatic recovery path for an invalid or partially
populated namespace.

1. Reset or power the node with BOOT released. Holding GPIO0 across reset would
   select the ESP32-S3 ROM download bootloader, where the application cannot
   observe the button.
2. When the application serial log opens the 30-second bootstrap arming
   window, press BOOT and keep it continuously held for at least eight seconds.
3. Release BOOT only after the serial log reports exactly:

   ```text
   Credential store initialized: RFID=0 fingerprint=0
   ```

The firmware uses `esp_fill_random()` to create a non-zero 32-byte key, writes
`hmac_key`, `rfid_count=0`, and `fp_count=0` through an `NVS_READWRITE` handle,
and calls `nvs_commit()`. It never prints or exports the key. The operation
touches only `access_auth`; NVS initialization also refuses an automatic
whole-partition erase if recovery would otherwise be required.

The bootstrap API rechecks that `access_auth` is absent immediately before it
opens the namespace. If the namespace already exists, including an invalid
namespace, bootstrap refuses to replace it. This firmware intentionally does
not implement a destructive credential-store reset action; recovery of an
existing invalid store requires a separately reviewed, explicitly destructive
operator procedure.

After bootstrap, release BOOT once to arm runtime enrollment. Then hold BOOT
for three seconds to open the existing 30-second RFID enrollment window and
present one card. The eight-second startup hold cannot also open this runtime
window.

If the namespace, key, counts, or any entry is malformed, all credentials are
denied and the relay stays OFF.

Production provisioning must enable encrypted NVS/flash encryption and must never commit a generated
credential CSV or key material to source control.
