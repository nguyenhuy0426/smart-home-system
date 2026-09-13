# Environmental node host tests

Run without hardware:

```sh
# Run from node_sensor_enviroment/.
rm -rf /tmp/environment-node-tests
cmake -S test -B /tmp/environment-node-tests
cmake --build /tmp/environment-node-tests -j8
ctest --test-dir /tmp/environment-node-tests --output-on-failure
```

Current status: **9/9 passing** — `environment_safety_tests`, `prov_seal_tests`,
`mesh_opcode_tests`, `mesh_address_tests`, `mesh_prov_state_tests`,
`pairing_flow_tests`, `qr_render_tests`, `qr_decode_roundtrip`,
`qr_stack_budget`.

The tests cover protocol decoding, invalid-data rejection, calibration gating,
heater phases, bounded provisioning parsing, BME680 status flags, the bounded
GP2Y1010AU0F trimmed-mean filter, disarmed boot policy, exact bounded command
parsing, ADC precheck limits, single-path LED cleanup, shared-lock transaction
semantics, 600-second calibration statistics, two-slot NVS preservation,
truthful UI strings, delta clamping, telemetry/capabilities, and particulate
output omission rules.

`pairing_flow_tests` pins the fail-closed pairing contract shared with the access
node: if `display_qr` returns false, `pairing_fsm_start()` returns false without
enabling the provisioning beacon and zeroizes the Static OOB. The ST7789 is the
only channel that carries that secret to the operator, so a beacon nobody can
authenticate against must never be advertised.
