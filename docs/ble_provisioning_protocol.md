# BLE provisioning protocol

The ESP32 advertises as `EnergyMeter` and exposes one custom GATT service:

| Characteristic | UUID | Access | JSON payload/value |
| --- | --- | --- | --- |
| Device information | `4c721001-9c47-4fd2-a272-85eb00000000` | Read | `{"deviceId":"...","protocolVersion":2,"chip":"ESP32"}` |
| Wi-Fi configuration | `4c721002-9c47-4fd2-a272-85eb00000000` | Authenticated write | `{"ssid":"...","password":"..."}` |
| Supabase configuration | `4c721003-9c47-4fd2-a272-85eb00000000` | Authenticated write | `{"supabaseUrl":"https://...","supabaseApiKey":"..."}` |
| Provisioning status | `4c721004-9c47-4fd2-a272-85eb00000000` | Authenticated read, notify | See status JSON below |
| Time synchronization | `4c721005-9c47-4fd2-a272-85eb00000000` | Authenticated write | `{"timestamp":"2026-12-17T12:43:00"}` |
| Wi-Fi status | `4c721006-9c47-4fd2-a272-85eb00000000` | Authenticated read, notify | `{"connected":true}` |
| Internet status | `4c721007-9c47-4fd2-a272-85eb00000000` | Authenticated read, notify | `{"reachable":true}` |
| Device commands | `4c721008-9c47-4fd2-a272-85eb00000000` | Authenticated write | `{"command":"restart"}` or `{"command":"clearWifi"}` |
| Device authentication | `4c721009-9c47-4fd2-a272-85eb00000000` | Authenticated write | `{"deviceId":"...","deviceSecret":"..."}` |

The service UUID is `4c721000-9c47-4fd2-a272-85eb00000000`. Writes require encrypted, MITM-authenticated bonding with LE Secure Connections. The ESP32 creates a fresh six-digit pairing passkey on each boot and prints it to Serial when pairing is requested. The mobile app should use an authenticated pairing flow and never include credentials in logs or analytics.

The app should connect, complete passkey pairing, subscribe to provisioning status, then write the Wi-Fi, Supabase, and device-secret JSON objects. Each write is saved to Preferences; Wi-Fi reconnect starts after a configuration save. The app can then send the time synchronization object. `timestamp` is the device's UTC wall-clock time in `YYYY-MM-DDTHH:mm:ss` form, without a timezone suffix. Do not send secrets in the status/command characteristics.

The device secret is a random per-device value of at least 32 characters. Register its SHA-256 hash and the device owner's Supabase Auth UUID in `energy_monitor.device_registry`; see `supabase/DEVICE_INGEST_SETUP.md`. The raw secret is sent only in the encrypted BLE provisioning write and the HTTPS `x-device-secret` header. The firmware does not send a Supabase user JWT.

The largest accepted JSON object is 768 bytes. The client should negotiate the largest MTU supported by the phone and use a GATT long write when a payload exceeds one ATT packet. Provisioning status fields are `state`, `wifiConfigured`, `wifiConnected`, `internetConnected`, and `timeSynchronized`. Common states include `ready`, `pairing`, `paired`, `saving_wifi`, `saving_cloud`, `saving_device_secret`, `saved`, `time_synced`, and validation/save failures.

`clearWifi` removes the saved Wi-Fi credentials while preserving other configuration. `restart` reboots the device. Both commands require authenticated pairing.
