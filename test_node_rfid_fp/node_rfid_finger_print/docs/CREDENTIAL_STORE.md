# Access credential store

The firmware fails closed unless the `access_auth` NVS namespace contains the permanent fields below. `fp_del_txn` is optional and exists only while a deletion transaction is pending:

| NVS key | Type | Meaning |
|---|---|---|
| `hmac_key` | 32-byte blob | Per-node random HMAC-SHA256 key; all-zero is rejected |
| `rfid_count` | `u8`, 0–32 | Active RFID hash count |
| `fp_count` | `u8`, 0–32 | Active fingerprint hash count |
| `rfid00` … `rfid31` | string | `sha256:` plus 64 lowercase hex characters |
| `fp00` … `fp31` | string | HMAC hash of a two-byte big-endian fingerprint user ID |
| `fp_del_txn` | internal 4-byte blob | Temporary power-loss recovery marker during fingerprint deletion |

RFID hashes cover the validated 4/7/10-byte ISO14443A UID. Fingerprint hashes
cover `{user_id >> 8, user_id & 0xff}`. Raw fingerprint templates, the HMAC key,
and raw UIDs are never logged or transmitted by the credential store.

## Persistence ordering

RFID and fingerprint enrollment are idempotent. The hash entry is committed
before its count. A reset between commits leaves an inactive orphan outside the
count, which the next enrollment safely overwrites.

Fingerprint deletion uses a committed `fp_del_txn` marker before changing any
entry. If the deleted entry is not last, the final active hash is moved into its
slot, then `fp_count` is reduced. The orphan and marker are erased only after
the reduced count is durable. On the next boot, loading automatically completes
a valid interrupted transaction; malformed or unrecoverable transaction state
keeps the store unavailable and all access denied. Runtime write failure after
the marker is committed also sets `ready=false` immediately.

## Deliberate one-time local bootstrap

Bootstrap is available only while `access_auth` is completely absent; it is not
an automatic repair path for an invalid namespace.

1. Reset/power the node with BOOT released. Holding GPIO0 across reset selects
   the ESP32-S3 ROM downloader, where the application cannot observe the button.
2. During the logged 30-second bootstrap window, hold BOOT continuously for at
   least eight seconds.
3. Release only after:

   ```text
   Credential store initialized: RFID=0 fingerprint=0
   ```

`esp_fill_random()` generates a non-zero key. The firmware writes the key and
zero counts through `NVS_READWRITE`, commits, closes, clears temporary key
memory, reloads, and verifies both counts. It never prints or exports the key,
never erases unrelated namespaces, and refuses to replace an existing store.

After bootstrap, release BOOT to arm runtime RFID enrollment, then hold BOOT for
three seconds to open its 30-second card window. Fingerprint enrollment is a
separate active-high GPIO5 action and never changes the HMAC key.

Malformed keys, counts, hashes, or pending-delete state deny every credential
and keep the relay OFF. Production provisioning should enable NVS/flash
encryption and must never commit generated key material to source control.
