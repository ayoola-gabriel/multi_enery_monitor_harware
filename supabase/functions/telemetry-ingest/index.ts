import { createClient } from "npm:@supabase/supabase-js@2";

const SCHEMA = "energy_monitor";
const encoder = new TextEncoder();

type IncomingRecord = {
  id: string;
  device_id: string;
  timestamp: string;
  voltage: number;
  current: number;
  power: number;
  energy: number;
  frequency: number;
  power_factor: number;
};

function jsonResponse(status: number, body: Record<string, unknown>): Response {
  return new Response(JSON.stringify(body), {
    status,
    headers: { "content-type": "application/json; charset=utf-8" },
  });
}

async function sha256Hex(value: string): Promise<string> {
  const digest = await crypto.subtle.digest("SHA-256", encoder.encode(value));
  return Array.from(new Uint8Array(digest), (byte) => byte.toString(16).padStart(2, "0")).join("");
}

function constantTimeEqual(left: string, right: string): boolean {
  if (left.length !== right.length) return false;
  let difference = 0;
  for (let i = 0; i < left.length; i++) {
    difference |= left.charCodeAt(i) ^ right.charCodeAt(i);
  }
  return difference === 0;
}

function isTelemetryRecord(value: unknown, expectedDeviceId: string): value is IncomingRecord {
  if (value === null || typeof value !== "object") return false;
  const row = value as Record<string, unknown>;
  const numberFields = ["voltage", "current", "power", "energy", "frequency", "power_factor"];
  return typeof row.id === "string" && row.id.length > 0 && row.id.length <= 64 &&
    row.device_id === expectedDeviceId &&
    typeof row.timestamp === "string" &&
    /^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}$/.test(row.timestamp) &&
    !Number.isNaN(Date.parse(`${row.timestamp}Z`)) &&
    numberFields.every((field) => typeof row[field] === "number" && Number.isFinite(row[field]));
}

Deno.serve(async (request: Request): Promise<Response> => {
  if (request.method !== "POST") {
    return jsonResponse(405, { error: "method_not_allowed" });
  }

  const deviceId = request.headers.get("x-device-id")?.trim() ?? "";
  const deviceSecret = request.headers.get("x-device-secret") ?? "";
  if (!deviceId || deviceId.length > 32 || !deviceSecret || deviceSecret.length > 512) {
    return jsonResponse(401, { error: "device_credentials_required" });
  }

  const contentLength = Number(request.headers.get("content-length") ?? "0");
  if (contentLength > 2048) return jsonResponse(413, { error: "record_too_large" });

  const supabaseUrl = Deno.env.get("SUPABASE_URL");
  const serviceRoleKey = Deno.env.get("SUPABASE_SERVICE_ROLE_KEY");
  if (!supabaseUrl || !serviceRoleKey) {
    console.error("Required Supabase function environment is missing.");
    return jsonResponse(500, { error: "function_configuration_error" });
  }

  const admin = createClient(supabaseUrl, serviceRoleKey, {
    db: { schema: SCHEMA },
    auth: { persistSession: false, autoRefreshToken: false },
  });

  const { data: device, error: lookupError } = await admin
    .from("device_registry")
    .select("user_uid, device_secret_hash")
    .eq("device_id", deviceId)
    .eq("enabled", true)
    .maybeSingle();
  if (lookupError) {
    console.error("Device registry lookup failed:", lookupError.message);
    return jsonResponse(500, { error: "device_lookup_failed" });
  }
  if (!device || typeof device.user_uid !== "string" ||
      typeof device.device_secret_hash !== "string" ||
      !constantTimeEqual(await sha256Hex(deviceSecret), device.device_secret_hash.toLowerCase())) {
    return jsonResponse(401, { error: "invalid_device_credentials" });
  }

  let payload: unknown;
  try {
    payload = await request.json();
  } catch {
    return jsonResponse(400, { error: "invalid_json" });
  }
  // Accept a one-element array for compatibility with the previous firmware;
  // new firmware sends the row directly as a JSON object.
  const input = Array.isArray(payload) && payload.length === 1 ? payload[0] : payload;
  if (!isTelemetryRecord(input, deviceId)) {
    return jsonResponse(400, { error: "invalid_telemetry_record" });
  }

  const record = input as IncomingRecord;
  const row = {
    id: record.id,
    device_id: record.device_id,
    user_uid: device.user_uid,
    timestamp: `${record.timestamp}Z`,
    voltage: record.voltage,
    current: record.current,
    power: record.power,
    energy: record.energy,
    frequency: record.frequency,
    power_factor: record.power_factor,
  };

  const { error: insertError } = await admin.from("telemetry").upsert([row], {
    onConflict: "id",
    ignoreDuplicates: false,
  });
  if (insertError) {
    console.error("Telemetry insert failed:", insertError.message);
    return jsonResponse(500, { error: "telemetry_insert_failed" });
  }

  return jsonResponse(200, { accepted: 1, user_uid: device.user_uid });
});
