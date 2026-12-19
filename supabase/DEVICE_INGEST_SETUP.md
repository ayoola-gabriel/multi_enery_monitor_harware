# Device telemetry Edge Function setup

The ESP32 sends telemetry to `telemetry-ingest` using a per-device secret. The
database stores only the SHA-256 hash of that secret. The function resolves the
device's `user_uid` from `energy_monitor.device_registry` and adds it to every
telemetry row.

## 1. Apply the database migration

Run `migrations/20261218000000_device_ingest.sql` in the Supabase SQL Editor.
The `energy_monitor` schema must be exposed to the Data API for the function's
database client to use it.

## 2. Deploy the function

From this project directory, link the Supabase CLI to your project and deploy:

```text
supabase link --project-ref YOUR_PROJECT_REF
supabase functions deploy telemetry-ingest
```

The function uses Supabase's server-side `SUPABASE_SERVICE_ROLE_KEY` environment
variable. Never copy that key to the ESP32 or React app.

## 3. Create a device secret

Run this in PowerShell to create a random 32-byte secret and its SHA-256 hash:

```powershell
$bytes = New-Object byte[] 32
$rng = [Security.Cryptography.RandomNumberGenerator]::Create()
$rng.GetBytes($bytes)
$deviceSecret = -join ($bytes | ForEach-Object { $_.ToString('x2') })
$sha = [Security.Cryptography.SHA256]::Create()
$deviceSecretHash = -join ($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($deviceSecret)) | ForEach-Object { $_.ToString('x2') })
Write-Output "DEVICE_SECRET=$deviceSecret"
Write-Output "DEVICE_SECRET_HASH=$deviceSecretHash"
```

Keep `DEVICE_SECRET` private. Insert only its hash into the registry, using the
device ID shown by the ESP32's BLE device-information characteristic and the
UUID of the Supabase Auth user who owns the meter:

```sql
insert into energy_monitor.device_registry
  (device_id, user_uid, device_secret_hash)
values
  ('YOUR_DEVICE_ID', 'AUTH_USER_UUID', 'DEVICE_SECRET_HASH')
on conflict (device_id) do update
set user_uid = excluded.user_uid,
    device_secret_hash = excluded.device_secret_hash,
    enabled = true;
```

## 4. Provision over BLE

Keep the existing Cloud Configuration write for `supabaseUrl` and
`supabaseApiKey`. Write this JSON to the Device Authentication characteristic
(`4c721009-9c47-4fd2-a272-85eb00000000`):

```json
{"deviceId":"YOUR_DEVICE_ID","deviceSecret":"DEVICE_SECRET"}
```

The secret must be at least 32 characters. Provision it over the bonded,
encrypted BLE connection and do not include it in serial logs or screenshots.

The function accepts one telemetry JSON object per POST. The device captures
one row every minute; failed rows remain in the SD queue and retry in order.
The function is called at:
`https://YOUR_PROJECT_REF.supabase.co/functions/v1/telemetry-ingest`.
Retries are idempotent on `id`.
