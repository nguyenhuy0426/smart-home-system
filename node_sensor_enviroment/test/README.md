# Environmental node host tests

Run without hardware:

```sh
cmake -S test -B /tmp/environment-node-tests
cmake --build /tmp/environment-node-tests --clean-first
ctest --test-dir /tmp/environment-node-tests --output-on-failure
```

The tests cover protocol decoding, invalid-data rejection, calibration gating,
heater phases, bounded provisioning parsing, BME680 status flags, the bounded
GP2Y1010AU0F trimmed-mean filter, disarmed boot policy, exact bounded command
parsing, ADC precheck limits, single-path LED cleanup, shared-lock transaction
semantics, 600-second calibration statistics, two-slot NVS preservation,
truthful UI strings, delta clamping, telemetry/capabilities, and particulate
output omission rules.
