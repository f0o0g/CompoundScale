-- Immutable input releases. C++ uses the raw JSON text for reproducible hashes.
BEGIN;
CREATE SCHEMA IF NOT EXISTS cs;
CREATE TABLE IF NOT EXISTS cs.release (
  id text PRIMARY KEY, created_at timestamptz NOT NULL DEFAULT now(),
  batch json NOT NULL, source_dir text NOT NULL,
  CHECK (json_typeof(batch->'securities') = 'array')
);
CREATE TABLE IF NOT EXISTS cs.active_release (
  slot int PRIMARY KEY CHECK(slot=1), release_id text NOT NULL REFERENCES cs.release(id),
  updated_cn text NOT NULL
);
CREATE TABLE IF NOT EXISTS cs.user_state (
  owner_id text PRIMARY KEY, state jsonb NOT NULL,
  updated_at timestamptz NOT NULL DEFAULT now()
);
CREATE TABLE IF NOT EXISTS cs.valuation_history (
  owner_id text NOT NULL, code text NOT NULL, versions jsonb NOT NULL,
  PRIMARY KEY (owner_id,code), CHECK (jsonb_typeof(versions) = 'array')
);
CREATE TABLE IF NOT EXISTS cs.note (
  id text PRIMARY KEY, article jsonb NOT NULL,
  CHECK (id = article->>'id' AND article->>'status' IN ('draft','published'))
);
CREATE OR REPLACE VIEW cs.security AS
  SELECT r.id AS release_id, s->>'code' AS code, s->>'name' AS name, s AS record
  FROM cs.release r CROSS JOIN LATERAL json_array_elements(r.batch->'securities') s;
CREATE OR REPLACE VIEW cs.quote AS
  SELECT release_id,code,(q->>'date')::date AS day,(q->>'close')::numeric AS price,q AS record
  FROM cs.security s CROSS JOIN LATERAL json_array_elements(s.record->'quotes') q;
CREATE OR REPLACE VIEW cs.filing AS
  SELECT release_id,code,(f->>'period')::date AS period,f->>'pub' AS published,f AS record
  FROM cs.security s CROSS JOIN LATERAL json_array_elements(s.record->'filings') f;
CREATE OR REPLACE VIEW cs.dividend_event AS
  SELECT release_id,code,d->>'id' AS event_id,d AS record
  FROM cs.security s CROSS JOIN LATERAL json_array_elements(s.record->'dividends') d;
CREATE OR REPLACE VIEW cs.share_event AS
  SELECT release_id,code,(d->>'date')::date AS effective,d AS record
  FROM cs.security s CROSS JOIN LATERAL json_array_elements(s.record->'shares') d;
COMMIT;
