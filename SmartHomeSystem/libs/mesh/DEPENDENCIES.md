# Offline BLE Mesh dependencies

The production Soong build performs no remote resolution. These files were
downloaded from Maven Central, hashed before vendoring, and their required
external packages were confirmed with `jdeps` against `classes.jar` from the
Nordic AAR.

| Soong module | Maven coordinate | SHA-256 | License |
|---|---|---|---|
| `smarthome-nordic-mesh-3.4.0` | `no.nordicsemi.android:mesh:3.4.0` | `c5860880409a7b775d1c0879daf4bc0abf7c761a451c5d1b1abcb128a7b71591` | BSD-3-Clause |
| `smarthome-gson-2.11.0` | `com.google.code.gson:gson:2.11.0` | `57928d6e5a6edeb2abd3770a8f95ba44dce45f3b23b7a9dc2b309c581552a78b` | Apache-2.0 |
| `smarthome-spongycastle-core-1.58.0.0` | `com.madgag.spongycastle:core:1.58.0.0` | `199617dd5698c5a9312b898c0a4cec7ce9dd8649d07f65d91629f58229d72728` | MIT |
| `smarthome-spongycastle-prov-1.58.0.0` | `com.madgag.spongycastle:prov:1.58.0.0` | `092fd09e7006b0814980513b013d4c2b3ffd24a49a635ab4b2d204bb51af1727` | MIT |

Artifact base URL:
`https://repo1.maven.org/maven2/<group path>/<artifact>/<version>/`.
The authoritative 3.4.0 POM has SHA-256
`a722eb18e7323357147620da8243ccb42c00786b12968aff074759342768a1df`.

Bytecode references require Android framework APIs plus
`androidx.annotation`, Room runtime/migration/util, AndroidX SQLite, Gson, and
SpongyCastle. The AOSP tree supplies annotation/Room/SQLite under the exact
Soong names in `Android.bp`; the version-pinned Gson and SpongyCastle jars are
local imports. No dependency is fetched during `m SmartHomeSystem`.

License texts are stored in `LICENSES/`. The Nordic source and license are at
`https://github.com/NordicSemiconductor/Android-nRF-Mesh-Library`; Gson at
`https://github.com/google/gson`; SpongyCastle at
`https://github.com/rtyley/spongycastle`.
