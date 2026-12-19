-- Current device-ingest schema. This mirrors
-- supabase/migrations/20261218000000_device_ingest.sql for manual use in the
-- Supabase SQL Editor. Add energy_monitor to Project Settings > API > Exposed
-- schemas so the Edge Function can access it through the Data API.

create schema if not exists energy_monitor;

create table if not exists energy_monitor.device_registry (
  device_id text primary key,
  user_uid uuid not null references auth.users(id) on delete cascade,
  device_secret_hash text not null check (device_secret_hash ~ '^[0-9a-f]{64}$'),
  enabled boolean not null default true,
  created_at timestamptz not null default now()
);

create table if not exists energy_monitor.telemetry (
  id text primary key,
  device_id text not null,
  user_uid uuid not null references auth.users(id),
  timestamp timestamptz not null,
  voltage double precision not null,
  current double precision not null,
  power double precision not null,
  energy double precision not null,
  frequency double precision not null,
  power_factor double precision not null
);

alter table energy_monitor.telemetry
  add column if not exists user_uid uuid references auth.users(id);

create unique index if not exists telemetry_id_uidx
  on energy_monitor.telemetry (id);
create index if not exists telemetry_user_timestamp_idx
  on energy_monitor.telemetry (user_uid, timestamp desc);

alter table energy_monitor.device_registry enable row level security;
alter table energy_monitor.telemetry enable row level security;

revoke all on energy_monitor.device_registry from anon, authenticated;
revoke all on energy_monitor.telemetry from anon, authenticated;
grant usage on schema energy_monitor to service_role, authenticated;
grant all on energy_monitor.device_registry to service_role;
grant all on energy_monitor.telemetry to service_role;
grant select on energy_monitor.telemetry to authenticated;

drop policy if exists telemetry_owner_read on energy_monitor.telemetry;
create policy telemetry_owner_read on energy_monitor.telemetry
  for select to authenticated using (user_uid = (select auth.uid()));
